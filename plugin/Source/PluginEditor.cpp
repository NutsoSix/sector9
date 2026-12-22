#include "PluginEditor.h"
#include "BuildInfo.h"                             // generated at build time: plugin/cmake/BuildInfo.cmake
#include "Chop.h"
#include "Stretch.h"
#include "Prefs.h"
#include <juce_dsp/juce_dsp.h>
#include <set>

using namespace ui;
using Shared = Sector9Editor::Shared;

namespace
{
const juce::String dragPrefix = "S9SAMPLE|";
const juce::StringArray imageExtensions { ".iso", ".bin", ".img", ".efe", ".ede", ".eda", ".gkh", ".out", ".s50", ".s55", ".s33", ".w30", ".hfe" };
const juce::StringArray audioExtensions { ".wav", ".aif", ".aiff", ".flac" };

juce::String noteName (int n) { return juce::MidiMessage::getMidiNoteName (n, true, true, 3); }
juce::String khz (double rate)     // 44100 -> "44.1k", 22050 -> "22.05k", 48000 -> "48k"
{
    auto s = juce::String (rate / 1000.0, 2);
    while (s.containsChar ('.') && (s.endsWithChar ('0') || s.endsWithChar ('.'))) s = s.dropLastCharacters (1);
    return s + "k";
}
juce::String family (const disk::Image& i)
{
    return i.format.startsWithIgnoreCase ("akai") ? "AKAI" : i.format.startsWithIgnoreCase ("ensoniq") ? "ENSONIQ" : "ROLAND";
}
bool hasExtension (const juce::File& f, const juce::StringArray& exts) { return exts.contains (f.getFileExtension().toLowerCase()); }

void lcdText (juce::Graphics& g, const juce::String& s, juce::Rectangle<int> r, juce::Colour c, float h = 19.0f,
              juce::Justification j = juce::Justification::centredLeft)
{
    g.setColour (c);
    g.setFont (Fonts::screen (h));
    g.drawText (s, r, j, true);
}

// ---------------------------------------------------------------- waveform (LCD) with loop region
struct Waveform : juce::Component
{
    std::vector<std::pair<float, float>> peaks;
    float loopA = -1.0f, loopB = -1.0f;       // fractions of the length
    juce::String caption, emptyText = "NO SAMPLE", loopLabel = "LOOP";
    std::vector<float> marks;                 // slice starts, fractions of the length
    int selected = -1;                        // highlighted slice
    // Mouse on the wave, as a fraction of the length. phase: 0 down, 1 drag, 2 up, 3 double-click.
    std::function<void (const juce::MouseEvent&, float, int)> onMouse;

    juce::Rectangle<float> inner() const { return getLocalBounds().toFloat().reduced (10.0f, 14.0f); }
    float fractionAt (float x) const { auto in = inner(); return juce::jlimit (0.0f, 1.0f, (x - in.getX()) / in.getWidth()); }
    float xAt (float f) const { auto in = inner(); return in.getX() + f * in.getWidth(); }
    void mouseDown (const juce::MouseEvent& e) override        { if (onMouse && ! peaks.empty()) onMouse (e, fractionAt (e.position.x), 0); }
    void mouseDrag (const juce::MouseEvent& e) override        { if (onMouse && ! peaks.empty()) onMouse (e, fractionAt (e.position.x), 1); }
    void mouseUp (const juce::MouseEvent& e) override          { if (onMouse && ! peaks.empty()) onMouse (e, fractionAt (e.position.x), 2); }
    void mouseDoubleClick (const juce::MouseEvent& e) override { if (onMouse && ! peaks.empty()) onMouse (e, fractionAt (e.position.x), 3); }

    void set (const juce::AudioBuffer<float>* audio, int loopStart, int loopEnd)
    {
        peaks.clear(); loopA = loopB = -1.0f;
        if (audio != nullptr && audio->getNumSamples() > 0)
        {
            const int n = audio->getNumSamples(), cols = 360;
            for (int c = 0; c < cols; ++c)
            {
                const int a = (int) ((juce::int64) n * c / cols), b = juce::jmax (a + 1, (int) ((juce::int64) n * (c + 1) / cols));
                float lo = 0, hi = 0;
                for (int ch = 0; ch < audio->getNumChannels(); ++ch)
                {
                    auto r = audio->findMinMax (ch, a, juce::jmin (b, n) - a);
                    lo = juce::jmin (lo, r.getStart()); hi = juce::jmax (hi, r.getEnd());
                }
                peaks.push_back ({ lo, hi });
            }
            if (loopStart >= 0 && loopEnd > loopStart) { loopA = (float) loopStart / n; loopB = (float) (loopEnd + 1) / n; }
        }
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        lcdBox (g, r);
        auto in = r.reduced (10.0f, 14.0f);
        g.setColour (col::lcdLine);
        g.fillRect (in.getX(), in.getCentreY(), in.getWidth(), 1.0f);
        if (peaks.empty()) { lcdText (g, emptyText, getLocalBounds(), col::dim, 22.0f, juce::Justification::centred); return; }
        if (loopA >= 0.0f)
        {
            const float x0 = in.getX() + loopA * in.getWidth(), x1 = in.getX() + loopB * in.getWidth();
            g.setColour (col::amber.withAlpha (0.09f));
            g.fillRect (x0, r.getY(), x1 - x0, r.getHeight());
            g.setColour (col::amber);
            g.fillRect (x0, r.getY() + 2, 2.0f, r.getHeight() - 4);
            g.fillRect (x1 - 2, r.getY() + 2, 2.0f, r.getHeight() - 4);
            lcdText (g, loopLabel, juce::Rectangle<float> (x0 + 6, r.getY() + 4, 120, 18).toNearestInt(), col::amber, 17.0f);
        }
        for (size_t k = 0; k < marks.size(); ++k)       // slices: shade the selected one, number each
        {
            const float x0 = in.getX() + marks[k] * in.getWidth();
            const float x1 = in.getX() + (k + 1 < marks.size() ? marks[k + 1] : 1.0f) * in.getWidth();
            if ((int) k == selected) { g.setColour (col::orange.withAlpha (0.16f)); g.fillRect (x0, r.getY(), x1 - x0, r.getHeight()); }
            g.setColour ((int) k == selected ? col::orange : col::amber);
            g.fillRect (x0, r.getY() + 2, 2.0f, r.getHeight() - 4);
            if (x1 - x0 > 16.0f)
                lcdText (g, juce::String ((int) k + 1).paddedLeft ('0', 2), juce::Rectangle<float> (x0 + 4, r.getY() + 3, 30, 18).toNearestInt(),
                         (int) k == selected ? col::orange : col::amber, 17.0f);
        }
        const float colW = in.getWidth() / (float) peaks.size(), mid = in.getCentreY(), half = in.getHeight() * 0.5f;
        for (size_t i = 0; i < peaks.size(); ++i)
        {
            const float x = in.getX() + (float) i * colW;
            const bool inLoop = loopA >= 0.0f && (float) i / peaks.size() >= loopA && (float) i / peaks.size() <= loopB;
            g.setColour (inLoop ? col::amber.withAlpha (0.85f) : col::cyan);
            const float top = mid - peaks[i].second * half, bot = mid - peaks[i].first * half;
            g.fillRect (x, top, juce::jmax (1.0f, colW - 1.0f), juce::jmax (1.0f, bot - top));
        }
        if (caption.isNotEmpty()) lcdText (g, caption, getLocalBounds().reduced (10, 4).removeFromBottom (18), col::cyan, 17.0f);
    }
};

// ---------------------------------------------------------------- MIDI learn menu
// Shared by knobs, buttons and menus: learn (or cancel), forget, and how the controller moves the value.
void showLearnMenu (Sector9Processor& proc, const juce::String& paramId, juce::Component* target)
{
    using Mode = Sector9Processor::CcMode;
    juce::PopupMenu m;
    const bool waiting = proc.learning() == paramId;
    auto* prm = proc.params.getParameter (paramId);
    m.addSectionHeader (prm != nullptr ? prm->getName (40).toUpperCase() : paramId);
    m.addItem (1, waiting ? "CANCEL MIDI LEARN" : "MIDI LEARN");
    if (const auto cc = proc.ccFor (paramId); cc.isNotEmpty())
    {
        m.addItem (2, "FORGET " + cc);
        juce::PopupMenu modes;
        const auto now = proc.ccMode (paramId);
        modes.addItem (10, "ABSOLUTE", true, now == Mode::absolute);
        modes.addItem (11, "SOFT TAKEOVER (NO JUMPS)", true, now == Mode::soft);
        modes.addItem (12, "RELATIVE ENCODER (64 +/- N)", true, now == Mode::rel64);
        modes.addItem (13, "RELATIVE ENCODER (2'S COMPLEMENT)", true, now == Mode::rel2c);
        m.addSubMenu ("CONTROLLER MODE", modes);
    }
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target),
                     [p = &proc, paramId, waiting, safe = juce::Component::SafePointer<juce::Component> (target)] (int r)
                     {
                         if (safe == nullptr) return;              // the editor closed
                         if (r == 1) p->learn (waiting ? juce::String() : paramId);
                         if (r == 2) p->forget (paramId);
                         if (r >= 10 && r <= 13) p->setCcMode (paramId, (Mode) (r - 10));
                     });
}

// "CC20 REL", "MIDI LEARN" while waiting, or empty: for controls without room for the knob's label.
juce::String learnTag (const Sector9Processor& proc, const juce::String& paramId)
{
    using Mode = Sector9Processor::CcMode;
    if (proc.learning() == paramId) return "MIDI LEARN";
    const auto cc = proc.ccFor (paramId).upToFirstOccurrenceOf (" CH", false, false).removeCharacters (" ");
    if (cc.isEmpty()) return {};
    const auto m = proc.ccMode (paramId);
    return cc + (m == Mode::soft ? " SOFT" : m == Mode::absolute ? "" : " REL");
}

// A button or menu that opens the learn menu on right-click instead of acting on it.
template <class Base> struct Learnable : Base
{
    using Base::Base;
    Sector9Processor* proc = nullptr;
    std::function<juce::String()> learnId;
    void learnable (Sector9Processor& p, std::function<juce::String()> id) { proc = &p; learnId = std::move (id); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && proc != nullptr && learnId) { showLearnMenu (*proc, learnId(), this); return; }
        Base::mouseDown (e);
    }
    void mouseUp (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu()) Base::mouseUp (e); }
    void mouseDrag (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu()) Base::mouseDrag (e); }
};

// ---------------------------------------------------------------- knob with label and LCD value
struct Knob : juce::Component, private juce::Timer
{
    // Right-click: MIDI learn / forget. The slider leaves right-clicks to the knob instead of turning.
    struct LearnSlider : juce::Slider
    {
        using juce::Slider::Slider;
        std::function<void()> onMenu;
        void mouseDown (const juce::MouseEvent& e) override { if (e.mods.isPopupMenu()) { if (onMenu) onMenu(); return; } juce::Slider::mouseDown (e); }
        void mouseDrag (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu()) juce::Slider::mouseDrag (e); }
        void mouseUp (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu()) juce::Slider::mouseUp (e); }
    };
    LearnSlider slider { juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox };
    juce::String name, paramId, shownCC;
    bool shownLearning = false, blink = true;
    Sector9Processor* proc = nullptr;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> att;
    std::function<juce::String (double)> format;

    Knob (juce::AudioProcessorValueTreeState& s, const juce::String& id, juce::String label, juce::Colour pointer, std::function<juce::String (double)> f)
        : name (std::move (label)), format (std::move (f))
    {
        proc = dynamic_cast<Sector9Processor*> (&s.processor);
        slider.onMenu = [this] { showMenu(); };
        startTimerHz (8);
        slider.setColour (juce::Slider::thumbColourId, pointer);
        slider.setRotaryParameters (juce::degreesToRadians (225.0f), juce::degreesToRadians (495.0f), true);
        addAndMakeVisible (slider);
        bind (s, id);
        slider.onValueChange = [this] { repaint(); };
    }
    void bind (juce::AudioProcessorValueTreeState& s, const juce::String& id)     // per-pad knobs follow the selection
    {
        paramId = id;
        att.reset();
        att = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (s, id, slider);
        if (auto* p = s.getParameter (id)) slider.setDoubleClickReturnValue (true, p->convertFrom0to1 (p->getDefaultValue()));
        repaint();
    }
    void showMenu() { if (proc != nullptr) showLearnMenu (*proc, paramId, this); }
    void timerCallback() override        // follow the MIDI map: the CC tag, and a blinking label while learning
    {
        if (proc == nullptr) return;
        const bool learningThis = proc->learning() == paramId;
        const auto cc = proc->ccFor (paramId);
        blink = ! blink;
        if (learningThis || learningThis != shownLearning || cc != shownCC) { shownLearning = learningThis; shownCC = cc; repaint(); }
    }
    void resized() override { slider.setBounds (getLocalBounds().removeFromTop (62)); }
    void paint (juce::Graphics& g) override
    {
        if (proc != nullptr) { shownLearning = proc->learning() == paramId; shownCC = proc->ccFor (paramId); }
        g.setFont (Fonts::label (10.0f).withExtraKerningFactor (0.08f));
        if (shownLearning)                           // waiting for a controller: a blinking amber chip
        {
            const auto chip = juce::Rectangle<float> ((float) getWidth() / 2 - 40, 63, 80, 15);
            g.setColour (blink ? col::amber : col::amber.withAlpha (0.45f));
            g.fillRoundedRectangle (chip, 2.0f);
            g.setColour (col::lcd);
            g.drawText ("MIDI LEARN", chip, juce::Justification::centred);
        }
        else                                         // a learned knob names its controller: "OUTPUT - CC7"
        {
            g.setColour (col::ink);
            const auto cc = shownCC.upToFirstOccurrenceOf (" CH", false, false).removeCharacters (" ");
            g.drawText (cc.isEmpty() ? name : name + " - " + cc, 0, 64, getWidth(), 14, juce::Justification::centred);
        }
        const auto v = format (slider.getValue());
        const int w = juce::jmin (getWidth(), 76);
        auto chip = juce::Rectangle<int> ((getWidth() - w) / 2, 80, w, 20);
        g.setColour (col::lcd);
        g.fillRoundedRectangle (chip.toFloat(), 2.0f);
        lcdText (g, v, chip, col::cyan, 17.0f, juce::Justification::centred);
    }
};

// ---------------------------------------------------------------- disk sample drag payload
juce::var dragFor (const Shared& sh, const disk::Image& img, const disk::SampleInfo& s)
{
    return dragPrefix + sh.imageFile (&img).getFullPathName() + "|" + s.id;
}

bool dropOnPad (Shared& sh, int pad, const juce::var& desc)
{
    const auto d = desc.toString();
    if (! d.startsWith (dragPrefix)) return false;
    const auto rest = d.fromFirstOccurrenceOf (dragPrefix, false, false);
    const auto* img = sh.imageFor (rest.upToFirstOccurrenceOf ("|", false, false));
    const auto* s = img != nullptr ? img->find (rest.fromFirstOccurrenceOf ("|", false, false)) : nullptr;
    juce::String error;
    if (s == nullptr || ! sh.proc.loadFromDisk (pad, *img, *s, error)) { sh.say ("could not load: " + error); return false; }
    sh.pad = pad;
    sh.say (s->name + " -> PAD " + juce::String (pad + 1).paddedLeft ('0', 2));
    sh.notify();
    return true;
}

void mountFiles (Shared& sh, const juce::StringArray& files, bool fromCrate = false)
{
    sh.say ("reading " + juce::String (files.size()) + " image(s)...");
    sh.proc.mountAsync (files, [&sh, editorAlive = sh.alive] (int mounted, juce::StringArray failed)
    {
        if (! *editorAlive) return;
        sh.say (failed.isEmpty() ? juce::String (mounted) + " image(s) mounted" : failed.joinIntoString ("  "));
        sh.notify();
    }, fromCrate);
}

void chooseImages (Shared& sh, std::unique_ptr<juce::FileChooser>& chooser)
{
    chooser = std::make_unique<juce::FileChooser> ("Mount sampler disk images", juce::File(),
                                                   "*.iso;*.bin;*.img;*.efe;*.ede;*.eda;*.out;*.s50;*.s55;*.s33;*.w30;*.hfe;*");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                            | juce::FileBrowserComponent::canSelectMultipleItems,
                          [&sh] (const juce::FileChooser& fc)
                          {
                              juce::StringArray paths;
                              for (auto& f : fc.getResults()) paths.add (f.getFullPathName());
                              if (! paths.isEmpty()) mountFiles (sh, paths);
                          });
}

// ================================================================ ENGINE page pieces

// Disk / sector browser: mounted images, each expandable to its samples.
struct Browser : Panel, juce::ListBoxModel
{
    Shared& sh;
    juce::ListBox list { {}, this };
    juce::TextButton mountB { "MOUNT" }, wavB { "LOAD WAVS" }, toPadB { "-> PAD" };
    std::unique_ptr<juce::FileChooser> chooser;
    std::set<const disk::Image*> open;
    struct Row { const disk::Image* img; int sample; };
    std::vector<Row> rows;

    explicit Browser (Shared& s) : Panel ("DISK - SECTOR BROWSER"), sh (s)
    {
        aside = ".ISO .BIN .IMG .EFE .OUT .HFE";
        list.setRowHeight (19);
        list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        addAndMakeVisible (list);
        for (auto* b : { &mountB, &wavB, &toPadB }) addAndMakeVisible (b);
        mountB.onClick = [this] { chooseImages (sh, chooser); };
        wavB.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Folder of WAVs (the first 16 load onto the pads)");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      if (! fc.getResult().isDirectory()) return;
                                      sh.say (juce::String (sh.proc.loadFolder (fc.getResult())) + " WAV(s) loaded onto pads");
                                      sh.notify();
                                  });
        };
        toPadB.onClick = [this] { loadSelected(); };
        refresh();
    }

    void loadSelected()
    {
        if (auto* s = sh.sample())
        {
            juce::String error;
            if (sh.proc.loadFromDisk (sh.pad, *sh.image, *s, error)) sh.say (s->name + " -> PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2));
            else sh.say ("could not load: " + error);
            sh.notify();
        }
    }

    void refresh()
    {
        rows.clear();
        for (auto& m : sh.proc.mounted())
        {
            rows.push_back ({ m.image.get(), -1 });
            if (open.count (m.image.get()))
                for (int i = 0; i < (int) m.image->samples.size(); ++i) rows.push_back ({ m.image.get(), i });
        }
        list.updateContent();
        list.repaint();
    }

    void resized() override
    {
        auto r = content();
        auto buttons = r.removeFromBottom (30);
        r.removeFromBottom (6);
        list.setBounds (r.reduced (8, 6));
        const int w = (buttons.getWidth() - 12) / 3;
        mountB.setBounds (buttons.removeFromLeft (w)); buttons.removeFromLeft (6);
        wavB.setBounds (buttons.removeFromLeft (w)); buttons.removeFromLeft (6);
        toPadB.setBounds (buttons);
    }

    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        auto r = content().withTrimmedBottom (36);
        lcdBox (g, r.toFloat());
        if (rows.empty())
            lcdText (g, "DROP DISK IMAGES HERE  OR  MOUNT", r.reduced (10, 8).removeFromTop (20), col::dim);
    }

    int getNumRows() override { return (int) rows.size(); }
    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (row >= (int) rows.size()) return;
        auto [img, si] = rows[(size_t) row];
        if (selected) g.fillAll (col::lcdLine);
        if (si < 0)
        {
            lcdText (g, juce::String (open.count (img) ? "v " : "> ") + sh.imageFile (img).getFileName().toUpperCase()
                          + " [" + family (*img) + "] " + juce::String (img->samples.size()), { 0, 0, w, h }, col::amber);
            return;
        }
        const auto& s = img->samples[(size_t) si];
        const bool cur = img == sh.image && s.id == sh.sampleId;
        const auto c = cur ? col::amber : col::cyan;
        lcdText (g, "  " + s.name.toUpperCase(), { 0, 0, w - 110, h }, c);
        lcdText (g, noteName (s.root), { w - 110, 0, 36, h }, c);
        lcdText (g, s.loopStart >= 0 ? "LP" : "--", { w - 72, 0, 24, h }, c);
        lcdText (g, khz (s.rate), { w - 46, 0, 46, h }, c);
    }
    void listBoxItemClicked (int row, const juce::MouseEvent&) override
    {
        if (row >= (int) rows.size()) return;
        auto [img, si] = rows[(size_t) row];
        if (si < 0) { if (! open.erase (img)) open.insert (img); refresh(); return; }
        sh.image = img; sh.sampleId = img->samples[(size_t) si].id; sh.programId = {};
        sh.notify();
    }
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent& e) override
    {
        listBoxItemClicked (row, e);
        if (row < (int) rows.size() && rows[(size_t) row].sample >= 0) loadSelected();
    }
    juce::var getDragSourceDescription (const juce::SparseSet<int>& sel) override
    {
        if (sel.isEmpty() || sel[0] >= (int) rows.size()) return {};
        auto [img, si] = rows[(size_t) sel[0]];
        return si < 0 ? juce::var() : dragFor (sh, *img, img->samples[(size_t) si]);
    }
};

const char* loopTypeName (int type)
{
    static const char* names[] = { "LOOP", "ALT LOOP", "LOOP+REL", "TIMED LOOP" };
    return names[juce::jlimit (0, 3, type)];
}

// Selected pad's sample, with its loop. Drag the loop's edges to move them; drag elsewhere to draw a new loop.
struct PadWave : Panel
{
    Shared& sh;
    Waveform wave;
    juce::TextButton playB { "AUDITION PAD" }, clearB { "CLEAR PAD" }, loopB { "LOOP: FWD" }, undoB { "UNDO" }, locateB { "LOCATE FOLDER..." };
    std::unique_ptr<juce::FileChooser> chooser;
    int dragEdge = -1;            // 0 start, 1 end, 2 new loop
    float anchor = 0.0f;

    explicit PadWave (Shared& s) : sh (s)
    {
        for (auto* c : { (juce::Component*) &wave, (juce::Component*) &playB, (juce::Component*) &clearB, (juce::Component*) &loopB, (juce::Component*) &undoB })
            addAndMakeVisible (c);
        addChildComponent (locateB);
        locateB.getProperties().set ("hot", true);
        locateB.setTooltip ("Pick a folder: every missing file is searched for there (and in its subfolders) by name");
        locateB.onClick = [this] { locate (sh, chooser); };
        wave.emptyText = "EMPTY PAD - DRAG A SAMPLE ONTO A PAD BELOW";
        playB.onClick = [this] { sh.proc.keyboard.noteOn (1, Sector9Processor::firstNote + sh.pad, 0.9f);
                                 juce::Timer::callAfterDelay (1500, [this] { sh.proc.keyboard.noteOff (1, Sector9Processor::firstNote + sh.pad, 0.0f); }); };
        clearB.onClick = [this] { sh.proc.clearPad (sh.pad); sh.notify(); };
        loopB.setTooltip ("Loop type: forward, alternate (ping-pong), loop until release, or off");
        loopB.onClick = [this] { cycleLoop(); };
        undoB.setTooltip ("Undo the last pad change (Ctrl+Z)");
        undoB.onClick = [this] { undo (sh); };
        wave.onMouse = [this] (const juce::MouseEvent&, float f, int phase) { mouse (f, phase); };
        refresh();
    }
    static void locate (Shared& sh, std::unique_ptr<juce::FileChooser>& chooser)
    {
        const auto first = [&] { for (int p = 0; p < Sector9Processor::numPads; ++p) if (sh.proc.missingOrigin (p).isNotEmpty()) return sh.proc.missingOrigin (p); return juce::String(); }();
        chooser = std::make_unique<juce::FileChooser> ("Where are the missing files? (subfolders are searched too)",
                                                       Sector9Processor::originFile (first).getParentDirectory());
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [&sh] (const juce::FileChooser& fc)
        {
            if (fc.getResult() == juce::File()) return;
            const int before = sh.proc.missingCount(), back = sh.proc.relink (fc.getResult());
            sh.say (juce::String (back) + " of " + juce::String (before) + " missing pad(s) relinked from " + fc.getResult().getFileName());
            sh.notify();
        });
    }
    static void undo (Shared& sh)
    {
        const auto what = sh.proc.undoName();
        sh.say (sh.proc.undo() ? "undone: " + what : juce::String ("nothing to undo"));
        sh.notify();
    }
    void cycleLoop()
    {
        const auto& src = sh.proc.padSource (sh.pad);
        if (src.empty()) return;
        const int n = src.audio.getNumSamples();
        if (src.loopStart < 0) sh.proc.setLoop (sh.pad, n / 2, n - 1, 0);                 // off -> forward over the second half
        else if (src.loopType == 0) sh.proc.setLoop (sh.pad, src.loopStart, src.loopEnd, 1);
        else if (src.loopType == 1) sh.proc.setLoop (sh.pad, src.loopStart, src.loopEnd, 2);
        else sh.proc.setLoop (sh.pad, -1, -1, 0);
        sh.notify();
    }
    void mouse (float f, int phase)
    {
        const auto& src = sh.proc.padSource (sh.pad);
        if (src.empty()) return;
        const float px = 8.0f / juce::jmax (1.0f, wave.inner().getWidth());
        if (phase == 0)
        {
            anchor = f;
            if (wave.loopA >= 0.0f && std::abs (f - wave.loopA) < px) dragEdge = 0;
            else if (wave.loopA >= 0.0f && std::abs (f - wave.loopB) < px) dragEdge = 1;
            else dragEdge = 2;
            return;
        }
        if (phase == 1)
        {
            if (dragEdge == 0) wave.loopA = juce::jmin (f, wave.loopB - px);
            else if (dragEdge == 1) wave.loopB = juce::jmax (f, wave.loopA + px);
            else if (std::abs (f - anchor) > px) { wave.loopA = juce::jmin (anchor, f); wave.loopB = juce::jmax (anchor, f); }
            wave.repaint();
            return;
        }
        if (phase == 2 && wave.loopA >= 0.0f && (dragEdge != 2 || std::abs (f - anchor) > px))
        {
            const int n = src.audio.getNumSamples();
            sh.proc.setLoop (sh.pad, (int) (wave.loopA * n), (int) (wave.loopB * n) - 1, src.loopStart >= 0 ? src.loopType : 0);
            sh.say ("loop " + juce::String ((int) (wave.loopA * n)) + "-" + juce::String ((int) (wave.loopB * n) - 1) + " on pad " + juce::String (sh.pad + 1));
            sh.notify();
        }
        dragEdge = -1;
    }
    void refresh()
    {
        const auto& src = sh.proc.padSource (sh.pad);
        title = "LOOP VIEW - PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2) + (src.empty() ? "" : " - " + src.name.toUpperCase());
        aside = src.empty() ? "" : khz (src.rate) + (src.audio.getNumChannels() > 1 ? " STEREO" : " MONO");
        wave.set (src.empty() ? nullptr : &src.audio, src.loopStart, src.loopEnd);
        wave.loopLabel = loopTypeName (src.loopType);
        const auto& lost = sh.proc.missingOrigin (sh.pad);
        wave.emptyText = lost.isNotEmpty() ? "MISSING: " + Sector9Processor::originFile (lost).getFullPathName().toUpperCase()
                                           : juce::String ("EMPTY PAD - DRAG A SAMPLE ONTO A PAD BELOW");
        locateB.setVisible (sh.proc.missingCount() > 0);
        wave.caption = src.empty() ? "" : "ROOT " + noteName (src.root) + "  -  "
                     + (src.loopStart >= 0 ? juce::String (loopTypeName (src.loopType)) + " " + juce::String (src.loopStart) + "-" + juce::String (src.loopEnd)
                                           : juce::String ("ONE-SHOT - DRAG ACROSS THE WAVE TO LOOP"))
                     + "  -  " + juce::String (src.audio.getNumSamples() / src.rate, 2) + " S";
        static const char* names[] = { "LOOP: FWD", "LOOP: ALT", "LOOP: +REL", "LOOP: TIMED" };
        loopB.setButtonText (src.loopStart < 0 ? "LOOP: OFF" : names[juce::jlimit (0, 3, src.loopType)]);
        undoB.setEnabled (sh.proc.undoName().isNotEmpty());
        repaint();
    }
    void resized() override
    {
        auto r = content();
        auto b = r.removeFromBottom (30);
        r.removeFromBottom (6);
        wave.setBounds (r);
        playB.setBounds (b.removeFromLeft (130)); b.removeFromLeft (6);
        clearB.setBounds (b.removeFromLeft (110)); b.removeFromLeft (6);
        loopB.setBounds (b.removeFromLeft (120));
        undoB.setBounds (b.removeFromRight (90)); b.removeFromRight (6);
        locateB.setBounds (b.removeFromRight (150));
    }
};

// Vintage DAC / machine model picker.
struct DacPanel : Panel
{
    Shared& sh;
    struct Machine : Learnable<juce::Button>
    {
        int index;
        explicit Machine (int i) : Learnable<juce::Button> (machines()[(size_t) i].name), index (i) { setClickingTogglesState (false); }
        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            const bool on = getToggleState();
            bevel (g, getLocalBounds().toFloat(), on ? col::cyan : (over ? col::button.brighter (0.05f) : col::button), col::buttonLight, col::chassisDark, ! down);
            const auto& m = machines()[(size_t) index];
            g.setColour (on ? col::lcd : col::ink);
            g.setFont (Fonts::label (12.0f));
            g.drawText (m.name, 8, 2, getWidth() - 12, 14, juce::Justification::left);
            g.setFont (Fonts::text (10.0f));
            const auto spec = (m.bits ? juce::String (m.bits) + "-BIT " : juce::String ("32F ")) + (m.rate > 0 ? khz (m.rate) + " " : juce::String())
                            + (m.interp == Interp::hold ? "HOLD" : m.interp == Interp::linear ? "LINEAR" : "CUBIC") + "  " + juce::String (m.voices) + "V";
            g.drawText (spec, 8, 15, getWidth() - 12, 12, juce::Justification::left);
        }
    };
    juce::OwnedArray<Machine> buttons;

    explicit DacPanel (Shared& s) : Panel ("VINTAGE DAC / INTERPOLATION"), sh (s)
    {
        for (int i = 0; i < (int) machines().size(); ++i)
        {
            auto* b = buttons.add (new Machine (i));
            b->setTooltip (juce::String (machines()[(size_t) i].status) + "\nRight-click: MIDI learn the machine choice");
            b->learnable (sh.proc, [] { return juce::String ("machine"); });
            b->onClick = [this, i]
            {
                auto* prm = sh.proc.params.getParameter ("machine");
                prm->setValueNotifyingHost (prm->convertTo0to1 ((float) i));
            };
            addAndMakeVisible (b);
        }
        update();
    }
    void paint (juce::Graphics& g) override { aside = learnTag (sh.proc, "machine"); Panel::paint (g); }
    void update()
    {
        const int m = (int) sh.proc.params.getRawParameterValue ("machine")->load();
        for (auto* b : buttons) b->setToggleState (b->index == m, juce::dontSendNotification);
        if (const auto tag = learnTag (sh.proc, "machine"); tag != aside) { aside = tag; repaint(); }
    }
    void resized() override
    {
        auto r = content();
        const int rowsN = (buttons.size() + 1) / 2, h = (r.getHeight() - (rowsN - 1) * 4) / rowsN, w = (r.getWidth() - 5) / 2;
        for (int i = 0; i < buttons.size(); ++i)
            buttons[i]->setBounds (r.getX() + (i % 2) * (w + 5), r.getY() + (i / 2) * (h + 4), w, h);
    }
};

// Drive / release / output / play mode.
struct Controls : Panel
{
    Shared& sh;
    Knob drive, release, output, keysPad;
    Learnable<juce::TextButton> padsB { "PADS" }, keysB { "KEYS" };
    juce::String modeTag;

    explicit Controls (Shared& s)
        : sh (s),
          drive (s.proc.params, "drive", "INPUT DRIVE", col::orange, [] (double v) { return "+" + juce::String (v, 1) + " DB"; }),
          release (s.proc.params, "release", "RELEASE", col::cyan, [] (double v) { return juce::String (v, v < 1 ? 2 : 1) + " S"; }),
          output (s.proc.params, "output", "OUTPUT", col::cyan, [] (double v) { return juce::String (v, 1) + " DB"; }),
          keysPad (s.proc.params, "keyspad", "KEYS PAD", col::amber, [] (double v) { return "PAD " + juce::String ((int) v).paddedLeft ('0', 2); })
    {
        for (auto* k : { &drive, &release, &output, &keysPad }) addAndMakeVisible (k);
        for (auto* b : { &padsB, &keysB }) addAndMakeVisible (b);
        padsB.onClick = [this] { setMode (0); };
        keysB.onClick = [this] { setMode (1); };
        for (auto* b : { &padsB, &keysB }) b->learnable (sh.proc, [] { return juce::String ("mode"); });
        update();
    }
    void setMode (int m)
    {
        auto* prm = sh.proc.params.getParameter ("mode");
        prm->setValueNotifyingHost (prm->convertTo0to1 ((float) m));
    }
    juce::String shownProgram;
    void update()
    {
        if (const auto tag = learnTag (sh.proc, "mode"); tag != modeTag) { modeTag = tag; repaint(); }
        if (sh.proc.programName() != shownProgram) { shownProgram = sh.proc.programName(); repaint(); }
        const bool keys = sh.proc.params.getRawParameterValue ("mode")->load() > 0.5f;
        padsB.setToggleState (! keys, juce::dontSendNotification);
        keysB.setToggleState (keys, juce::dontSendNotification);
    }
    void paint (juce::Graphics& g) override
    {
        modeTag = learnTag (sh.proc, "mode");
        Panel::paint (g);
        g.setColour (col::ink);
        g.setFont (Fonts::label (10.0f).withExtraKerningFactor (0.08f));
        g.drawText (modeTag.isEmpty() ? juce::String ("PLAY MODE") : "PLAY MODE - " + modeTag, modeArea().removeFromBottom (36).translated (0, 2),
                    juce::Justification::centredTop);
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.0f));
        const auto prog = sh.proc.programName();
        g.drawFittedText (prog.isNotEmpty() ? "PADS: NOTES 36-51, ONE PAD EACH.\nKEYS: PROGRAM " + prog.toUpperCase() + ", " + juce::String (sh.proc.programZones()) + " ZONES."
                                            : juce::String ("PADS: NOTES 36-51, ONE PAD EACH.\nKEYS: THE KEYS PAD ACROSS THE KEYBOARD."),
                          modeArea().removeFromBottom (26), juce::Justification::centredBottom, 2);
    }
    juce::Rectangle<int> modeArea() const { return getLocalBounds().reduced (10).removeFromRight (200); }
    void resized() override
    {
        auto r = getLocalBounds().reduced (10);
        auto mode = r.removeFromRight (200);
        auto top = mode.removeFromTop (30).withTrimmedTop (2);
        padsB.setBounds (top.removeFromLeft (95)); top.removeFromLeft (10); keysB.setBounds (top);
        const int w = r.getWidth() / 4;
        for (auto* k : { &drive, &release, &output, &keysPad })
            k->setBounds (r.removeFromLeft (w).withSizeKeepingCentre (juce::jmin (w, 96), 104));
    }
};

// One pad: click to play, drop a sample or a WAV on it.
struct Pad : juce::Component, juce::DragAndDropTarget, juce::FileDragAndDropTarget
{
    Shared& sh;
    int index, lastHits = 0;
    float flash = 0.0f;
    bool dragOver = false, held = false;

    Pad (Shared& s, int i) : sh (s), index (i) {}

    void paint (juce::Graphics& g) override
    {
        const auto& src = sh.proc.padSource (index);
        const bool sel = sh.pad == index;
        auto r = getLocalBounds().toFloat().reduced (1.0f);
        const auto base = src.empty() ? col::button.darker (0.08f) : col::button;
        g.setColour (base.interpolatedWith (col::cyan, flash));
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (juce::Colours::black.withAlpha (0.25f));
        g.fillRoundedRectangle (r.withTrimmedTop (r.getHeight() - 3.0f), 2.0f);
        g.setColour (dragOver ? col::amber : sel ? col::orange : col::chassisDark);
        g.drawRoundedRectangle (r, 4.0f, sel || dragOver ? 2.0f : 1.0f);

        auto in = getLocalBounds().reduced (8, 6);
        g.setColour (col::ink);
        g.setFont (Fonts::label (10.0f));
        g.drawText (juce::String (index + 1).paddedLeft ('0', 2), in.removeFromTop (13), juce::Justification::left);
        g.drawText (noteName (Sector9Processor::firstNote + index), in.withHeight (13).translated (0, -13), juce::Justification::right);
        auto foot = in.removeFromBottom (16);
        g.setFont (Fonts::label (12.0f));
        const auto& lost = sh.proc.missingOrigin (index);
        g.setColour (lost.isNotEmpty() ? col::orangeDark : src.empty() ? col::inkSoft : col::ink);
        g.drawFittedText (lost.isNotEmpty() ? "MISSING\n" + Sector9Processor::originFile (lost).getFileName().toUpperCase()
                                            : src.empty() ? juce::String ("--") : src.name.toUpperCase(), in, juce::Justification::centredLeft, 2);
        if (! src.empty())
        {
            g.setFont (Fonts::screen (16.0f));
            g.drawText (khz (src.rate) + (src.loopStart >= 0 ? " LP" : ""), foot, juce::Justification::left);
            const int bus = sh.proc.padBus (index);
            const int choke = (int) sh.proc.params.getRawParameterValue (Sector9Processor::padParam (index, "choke"))->load();
            juce::String tag = choke > 0 ? "C" + juce::String (choke) : juce::String();
            if (bus > 0) tag << (tag.isEmpty() ? "" : " ") << "OUT " << (bus + 1);                       // else: Out 1
            g.drawText (tag, foot, juce::Justification::right);
        }
    }
    void tick()
    {
        const int hits = sh.proc.padHits[(size_t) index].load();
        if (hits != lastHits) { lastHits = hits; flash = 1.0f; }
        if (flash > 0.0f) { flash = juce::jmax (0.0f, flash - 0.15f); repaint(); }
    }
    void mouseDown (const juce::MouseEvent&) override
    {
        sh.pad = index; sh.notify();
        sh.proc.keyboard.noteOn (1, Sector9Processor::firstNote + index, 0.9f);
        held = true;
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (held) sh.proc.keyboard.noteOff (1, Sector9Processor::firstNote + index, 0.0f);
        held = false;
    }
    bool isInterestedInDragSource (const SourceDetails& d) override { return d.description.toString().startsWith (dragPrefix); }
    void itemDragEnter (const SourceDetails&) override { dragOver = true; repaint(); }
    void itemDragExit (const SourceDetails&) override { dragOver = false; repaint(); }
    void itemDropped (const SourceDetails& d) override { dragOver = false; dropOnPad (sh, index, d.description); }
    bool isInterestedInFileDrag (const juce::StringArray& f) override { return f.size() == 1 && hasExtension (juce::File (f[0]), audioExtensions); }
    void fileDragEnter (const juce::StringArray&, int, int) override { dragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dragOver = false; repaint(); }
    void filesDropped (const juce::StringArray& f, int, int) override
    {
        dragOver = false;
        if (sh.proc.loadPad (index, juce::File (f[0]))) { sh.pad = index; sh.say (juce::File (f[0]).getFileName() + " -> PAD " + juce::String (index + 1)); }
        else sh.say ("could not read " + juce::File (f[0]).getFileName());
        sh.notify();
    }
};

struct PadGrid : Panel
{
    juce::OwnedArray<Pad> pads;
    explicit PadGrid (Shared& sh) { for (int i = 0; i < Sector9Processor::numPads; ++i) addAndMakeVisible (pads.add (new Pad (sh, i))); }
    void resized() override
    {
        auto r = getLocalBounds().reduced (8);
        const int w = (r.getWidth() - 7 * 6) / 8, h = (r.getHeight() - 6) / 2;
        for (int i = 0; i < pads.size(); ++i)    // bottom row 1-8, top row 9-16, as on a pad controller
            pads[i]->setBounds (r.getX() + (i % 8) * (w + 6), r.getY() + (i < 8 ? h + 6 : 0), w, h);
    }
};

struct PadInfo : Panel
{
    Shared& sh;
    int bound = -1, boundPage = -1, page = 0;      // page: 0 MIX, 1 ENV, 2 FILTER
    Knob k0, k1, k2, k3;
    juce::TextButton mixB { "MIX" }, envB { "ENV" }, fltB { "FILTER" };
    Learnable<juce::ComboBox> out, choke;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> outAtt, chokeAtt;
    juce::String outTag, chokeTag;
    juce::TextButton folderB { "LOAD FOLDER -> 16 PADS" }, clearAllB { "CLEAR ALL PADS" };

    static juce::String secs (double v) { return v < 0.0005 ? juce::String ("0 MS") : v < 1.0 ? juce::String (juce::roundToInt (v * 1000)) + " MS" : juce::String (v, 2) + " S"; }
    static juce::String pct (double v) { return juce::String (juce::roundToInt (v * 100)) + " %"; }

    explicit PadInfo (Shared& s)
        : Panel ("PAD INFO"), sh (s),
          k0 (s.proc.params, Sector9Processor::padParam (0, "tune"), "", col::amber, {}),
          k1 (s.proc.params, Sector9Processor::padParam (0, "level"), "", col::cyan, {}),
          k2 (s.proc.params, Sector9Processor::padParam (0, "pan"), "", col::cyan, {}),
          k3 (s.proc.params, Sector9Processor::padParam (0, "release"), "", col::cyan, {})
    {
        for (auto* k : { &k0, &k1, &k2, &k3 }) addAndMakeVisible (k);
        int i = 0;
        for (auto* b : { &mixB, &envB, &fltB })
        {
            b->onClick = [this, i] { page = i; follow(); resized(); };
            addAndMakeVisible (b); ++i;
        }
        out.addItem ("OUT AUTO", 1);
        for (int o = 1; o <= Sector9Processor::numPads; ++o) out.addItem ("OUT " + juce::String (o), o + 1);
        choke.addItem ("NO CHOKE", 1);
        for (int c = 1; c <= Sector9Processor::chokeGroups; ++c) choke.addItem ("CHOKE " + juce::String (c), c + 1);
        out.setTooltip ("Output: Auto = the pad's own output when the host enables it, else Out 1. Right-click: MIDI learn");
        choke.setTooltip ("Pads in the same choke group cut each other off, like open and closed hi-hats. Right-click: MIDI learn");
        out.learnable (sh.proc, [this] { return Sector9Processor::padParam (sh.pad, "out"); });
        choke.learnable (sh.proc, [this] { return Sector9Processor::padParam (sh.pad, "choke"); });
        addAndMakeVisible (out);
        addAndMakeVisible (choke);
        addAndMakeVisible (folderB);
        addAndMakeVisible (clearAllB);
        folderB.getProperties().set ("hot", true);
        folderB.setTooltip ("Loads the selected disk sample's folder (volume, instrument or bank) onto pads 1-16");
        folderB.onClick = [this]
        {
            if (auto* s = sh.sample()) { sh.say (juce::String (sh.proc.loadFolderFromDisk (*sh.image, s->folder, 0)) + " sample(s) from " + s->folder + " -> pads"); sh.notify(); }
            else sh.say ("select a disk sample first: its folder is what loads");
        };
        clearAllB.onClick = [this]
        {
            Sector9Processor::UndoGroup group (sh.proc, "clear all pads");
            for (int p = 0; p < Sector9Processor::numPads; ++p) sh.proc.clearPad (p);
            sh.notify();
        };
        follow();
    }
    juce::String shownProgram;
    juce::String shownTags;
    juce::String menuTags() const            // learned controllers on the OUT / CHOKE menus
    {
        return learnTag (sh.proc, Sector9Processor::padParam (sh.pad, "out")) + "|" + learnTag (sh.proc, Sector9Processor::padParam (sh.pad, "choke"));
    }
    void paintOverChildren (juce::Graphics& g) override     // each menu names its controller, before the arrow
    {
        for (auto [box, what] : { std::pair { (juce::Component*) &out, "out" }, { (juce::Component*) &choke, "choke" } })
            if (const auto tag = learnTag (sh.proc, Sector9Processor::padParam (sh.pad, what)); tag.isNotEmpty() && box->isVisible())
            {
                g.setColour (col::amber);
                g.setFont (Fonts::label (9.0f));
                g.drawText (tag, box->getBounds().withTrimmedRight (36), juce::Justification::centredRight);
            }
    }
    void follow()            // attach the controls to the selected pad's parameters, for the shown page
    {
        if (sh.proc.programName() != shownProgram) { shownProgram = sh.proc.programName(); repaint(); }
        if (const auto tag = menuTags(); tag != shownTags) { shownTags = tag; repaint(); }
        if (bound == sh.pad && boundPage == page) return;
        bound = sh.pad; boundPage = page;
        auto& ps = sh.proc.params;
        auto set = [&] (Knob& k, const char* id, const char* label, juce::Colour c, std::function<juce::String (double)> f)
        {
            k.name = label; k.format = std::move (f);
            k.slider.setColour (juce::Slider::thumbColourId, c);
            k.bind (ps, Sector9Processor::padParam (bound, id));
        };
        if (page == 0)
        {
            set (k0, "tune", "TUNE", col::amber, [] (double v) { return (v > 0 ? "+" : "") + juce::String (v, std::abs (v - std::round (v)) < 0.005 ? 0 : 2) + " ST"; });
            set (k1, "level", "LEVEL", col::cyan, [] (double v) { return v <= -47.95 ? juce::String ("-INF") : juce::String (v, 1) + " DB"; });
            set (k2, "pan", "PAN", col::cyan, [] (double v) { const int p = juce::roundToInt (v * 100); return p == 0 ? juce::String ("C") : (p < 0 ? "L" : "R") + juce::String (std::abs (p)); });
            outAtt.reset(); chokeAtt.reset();
            outAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (ps, Sector9Processor::padParam (bound, "out"), out);
            chokeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (ps, Sector9Processor::padParam (bound, "choke"), choke);
        }
        else if (page == 1)
        {
            set (k0, "attack", "ATTACK", col::amber, secs);
            set (k1, "decay", "DECAY", col::cyan, secs);
            set (k2, "sustain", "SUSTAIN", col::cyan, pct);
            set (k3, "release", "RELEASE", col::cyan, [] (double v) { return v < 0.0005 ? juce::String ("GLOBAL") : secs (v); });
        }
        else
        {
            set (k0, "cutoff", "CUTOFF", col::amber, [] (double v) { return v >= 19900 ? juce::String ("OPEN") : v >= 1000 ? juce::String (v / 1000, 1) + " KHZ" : juce::String (juce::roundToInt (v)) + " HZ"; });
            set (k1, "reso", "RESO", col::cyan, pct);
            set (k2, "velcut", "VEL>CUT", col::cyan, pct);
            set (k3, "vellevel", "VEL>LEVEL", col::cyan, pct);
        }
        mixB.setToggleState (page == 0, juce::dontSendNotification);
        envB.setToggleState (page == 1, juce::dontSendNotification);
        fltB.setToggleState (page == 2, juce::dontSendNotification);
        k3.setVisible (page != 0);
        out.setVisible (page == 0);
        choke.setVisible (page == 0);
        repaint();
    }
    juce::Rectangle<int> screenArea() const { return content().removeFromTop (64); }
    void paint (juce::Graphics& g) override
    {
        title = "PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2);
        Panel::paint (g);
        auto r = screenArea();
        lcdBox (g, r.toFloat());
        r = r.reduced (10, 4);
        const auto& src = sh.proc.padSource (sh.pad);
        auto line = [&] (const juce::String& s, juce::Colour c) { lcdText (g, s, r.removeFromTop (19), c, 18.0f); };
        // With a program loaded, the keys pad's knobs play it: say so where they are.
        const int keysPad = (int) sh.proc.params.getRawParameterValue ("keyspad")->load() - 1;
        if (sh.proc.programName().isNotEmpty() && sh.pad == keysPad)
        {
            line ("KEYS PAD - CONTROLS PROGRAM", col::amber);
            line (sh.proc.programName().toUpperCase() + "  " + juce::String (sh.proc.programZones()) + " ZONES", col::cyan);
            line ("ITS MIX, ENV AND FILTER PLAY IT", col::dim);
            return;
        }
        if (src.empty()) { line ("EMPTY", col::dim); return; }
        line (src.name.toUpperCase(), col::amber);
        line (khz (src.rate) + (src.audio.getNumChannels() > 1 ? " ST" : " MONO") + "  ROOT " + noteName (src.root)
                + (src.loopStart >= 0 ? juce::String ("  ") + loopTypeName (src.loopType) : juce::String ("  ONE-SHOT")), col::cyan);
        line (src.origin.contains ("|") ? "FROM " + juce::File (src.origin.upToFirstOccurrenceOf ("|", false, false)).getFileName().toUpperCase()
                                        : src.origin.isEmpty() ? juce::String ("NOT SAVED WITH THE SESSION")
                                                               : "FROM " + juce::File (src.origin.upToFirstOccurrenceOf ("#", false, false)).getFileName().toUpperCase(), col::dim);
    }
    void resized() override
    {
        auto tabs = getLocalBounds().reduced (8, 4).removeFromTop (18);
        for (auto* b : { &fltB, &envB, &mixB }) { b->setBounds (tabs.removeFromRight (b == &fltB ? 54 : 40)); tabs.removeFromRight (3); }
        auto r = content();
        r.removeFromTop (68);
        auto b = r.removeFromBottom (34);
        clearAllB.setBounds (b.removeFromRight (110)); b.removeFromRight (6);
        folderB.setBounds (b);
        r.removeFromBottom (6);
        if (page == 0)
        {
            auto combos = r.removeFromBottom (24);
            out.setBounds (combos.removeFromLeft (combos.getWidth() / 2 - 3)); combos.removeFromLeft (6);
            choke.setBounds (combos);
        }
        const int n = page == 0 ? 3 : 4, w = r.getWidth() / n;
        for (auto* k : { &k0, &k1, &k2, &k3 })
            if (k->isVisible()) k->setBounds (r.removeFromLeft (w).withSizeKeepingCentre (juce::jmin (w, 96), 104));
    }
};

struct EnginePage : juce::Component
{
    Browser browser; PadWave wave; DacPanel dac; Controls controls; PadGrid pads; PadInfo info;
    explicit EnginePage (Shared& sh) : browser (sh), wave (sh), dac (sh), controls (sh), pads (sh), info (sh)
    {
        for (juce::Component* c : { (juce::Component*) &browser, (juce::Component*) &wave, (juce::Component*) &dac,
                                    (juce::Component*) &controls, (juce::Component*) &pads, (juce::Component*) &info })
            addAndMakeVisible (c);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        auto row1 = r.removeFromTop (300); r.removeFromTop (8);
        auto row2 = r.removeFromTop (150); r.removeFromTop (8);
        browser.setBounds (row1.removeFromLeft (330)); row1.removeFromLeft (8); wave.setBounds (row1);
        dac.setBounds (row2.removeFromLeft (330)); row2.removeFromLeft (8); controls.setBounds (row2);
        info.setBounds (r.removeFromRight (330)); r.removeFromRight (8); pads.setBounds (r);
    }
    void refresh() { browser.refresh(); wave.refresh(); info.follow(); info.repaint(); for (auto* p : pads.pads) p->repaint(); }
    void tick() { dac.update(); controls.update(); info.follow(); for (auto* p : pads.pads) p->tick(); }
};

// ================================================================ LIBRARY page

struct LibraryPage : juce::Component, juce::TableListBoxModel
{
    // The crate list has its own model: ListBoxModel and TableListBoxModel share method names.
    struct CrateModel : juce::ListBoxModel
    {
        LibraryPage& page;
        explicit CrateModel (LibraryPage& p) : page (p) {}
        int getNumRows() override { return (int) page.crateRows.size(); }
        void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool sel) override { page.paintCrate (row, g, w, h, sel); }
        void listBoxItemClicked (int row, const juce::MouseEvent&) override { page.crateClicked (row); }
    };

    Shared& sh;
    Panel filterBar, crates { "CRATES" }, table, preview { "PREVIEW" };
    juce::Label searchLabel { {}, "SEARCH" };
    juce::TextEditor search;
    juce::OwnedArray<juce::TextButton> chips;
    juce::String familyFilter = "ALL";
    const disk::Image* crateFilter = nullptr;
    CrateModel crateModel { *this };
    juce::ListBox crateList { {}, &crateModel };
    juce::TableListBox rowsBox { {}, this };
    juce::TextButton mountB { "MOUNT" }, unmountB { "UNMOUNT" };
    Waveform wave;
    juce::AudioBuffer<float> previewAudio;
    juce::TextButton auditionB { "> AUDITION" }, autoB { "AUTO" }, stopB { "STOP" }, loadB { "LOAD TO PAD" }, folderB { "LOAD FOLDER -> PADS 1-16" },
                     zoneB { "+ ZONE IN LAYERS" };
    std::unique_ptr<juce::FileChooser> chooser;

    struct Row { const disk::Image* img; int sample; int program = -1; };   // program >= 0: a program row
    std::vector<Row> rows;
    struct Crate { const disk::Image* img; juce::String header; };
    std::vector<Crate> crateRows;

    explicit LibraryPage (Shared& s) : sh (s)
    {
        for (juce::Component* c : { (juce::Component*) &filterBar, (juce::Component*) &crates, (juce::Component*) &table, (juce::Component*) &preview })
            addAndMakeVisible (c);
        searchLabel.setFont (Fonts::label (11.0f).withExtraKerningFactor (0.15f));
        searchLabel.setColour (juce::Label::textColourId, col::ink);
        filterBar.addAndMakeVisible (searchLabel);
        search.setFont (Fonts::screen (19.0f));
        search.setTextToShowWhenEmpty ("NAME OR FOLDER", col::dim);
        search.onTextChange = [this] { rebuild(); };
        filterBar.addAndMakeVisible (search);
        for (auto name : { "ALL", "AKAI", "ENSONIQ", "ROLAND" })
        {
            auto* b = chips.add (new juce::TextButton (name));
            b->onClick = [this, b] { familyFilter = b->getButtonText(); rebuild(); };
            filterBar.addAndMakeVisible (b);
        }

        crates.screen = [this] { return crateList.getBounds().expanded (6); };
        table.screen = [this] { return rowsBox.getBounds().withTrimmedTop (rowsBox.getHeaderHeight()).expanded (0, 2); };
        crateList.setRowHeight (21);
        crateList.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        crates.addAndMakeVisible (crateList);
        crates.addAndMakeVisible (mountB);
        crates.addAndMakeVisible (unmountB);
        mountB.onClick = [this] { chooseImages (sh, chooser); };
        unmountB.onClick = [this]
        {
            if (crateFilter == nullptr) { sh.say ("select an image in CRATES to unmount it"); return; }
            const auto f = sh.imageFile (crateFilter);
            if (sh.image == crateFilter) { sh.image = nullptr; sh.sampleId = {}; sh.programId = {}; }
            crateFilter = nullptr;
            sh.proc.unmount (f);
            sh.notify();
        };

        auto& h = rowsBox.getHeader();
        int id = 1;
        for (auto [name, w] : { std::pair { "SAMPLE", 190 }, { "IMAGE", 150 }, { "FOLDER", 150 }, { "FAMILY", 66 },
                                { "RATE", 64 }, { "LOOP", 40 }, { "KEY", 44 }, { "LENGTH", 60 } })
            h.addColumn (name, id++, w, 30, -1, juce::TableHeaderComponent::notSortable);
        h.setStretchToFitActive (true);
        rowsBox.setHeaderHeight (18);
        rowsBox.setRowHeight (20);
        rowsBox.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        table.addAndMakeVisible (rowsBox);

        preview.addAndMakeVisible (wave);
        wave.emptyText = "SELECT A SAMPLE";
        for (auto* b : { &auditionB, &autoB, &stopB, &loadB, &folderB, &zoneB }) preview.addAndMakeVisible (b);
        zoneB.setTooltip ("Add the selected sample to the program on the keys as a new zone (on its root key; drag it into place on LAYERS)."
                          " Any disk, any make: an Akai kick under a Roland patch.");
        zoneB.onClick = [this] { addToLayers(); };
        autoB.setClickingTogglesState (true);
        autoB.setToggleState (Prefs::get().autoAudition(), juce::dontSendNotification);
        autoB.setTooltip ("Auto audition: a sample plays as soon as it is selected, by click or arrow keys (a preference for every SECTOR-9)");
        autoB.onClick = [this]
        {
            Prefs::get().setAutoAudition (autoB.getToggleState());
            sh.say (autoB.getToggleState() ? "auto audition on: selecting a sample plays it" : "auto audition off");
        };
        loadB.getProperties().set ("hot", true);
        auditionB.onClick = [this] { if (auto* s = sh.sample()) sh.proc.audition (*sh.image, *s); };
        stopB.onClick = [this] { sh.proc.stopAudition(); };
        loadB.onClick = [this]
        {
            if (auto* pr = sh.program())
            {
                juce::String error;
                if (sh.proc.loadProgram (*sh.image, *pr, error))
                {
                    auto* prm = sh.proc.params.getParameter ("mode");
                    prm->setValueNotifyingHost (prm->convertTo0to1 (1.0f));
                    sh.say ("PROGRAM " + pr->name + " -> KEYS (" + juce::String (sh.proc.programZones()) + " zones)" + (error.isNotEmpty() ? ": " + error : juce::String()));
                }
                else sh.say ("could not load the program: " + error);
                sh.notify();
            }
            else if (auto* s = sh.sample())
            {
                juce::String error;
                sh.say (sh.proc.loadFromDisk (sh.pad, *sh.image, *s, error) ? s->name + " -> PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2)
                                                                             : "could not load: " + error);
                sh.notify();
            }
        };
        folderB.onClick = [this]
        {
            if (sh.program() != nullptr) { sh.proc.clearProgram(); sh.say ("program cleared: KEYS plays the keys pad"); sh.notify(); }
            else if (auto* s = sh.sample()) { sh.say (juce::String (sh.proc.loadFolderFromDisk (*sh.image, s->folder, 0)) + " sample(s) -> pads 1-16"); sh.notify(); }
        };
        rebuild();
    }

    void rebuild()
    {
        crateRows.clear();
        crateRows.push_back ({ nullptr, "ALL IMAGES" });
        for (auto fam : { "AKAI", "ENSONIQ", "ROLAND" })
        {
            bool any = false;
            for (auto& m : sh.proc.mounted())
                if (family (*m.image) == fam)
                {
                    if (! any) crateRows.push_back ({ nullptr, juce::String ("v ") + fam });
                    any = true;
                    crateRows.push_back ({ m.image.get(), {} });
                }
        }
        crateList.updateContent(); crateList.repaint();

        rows.clear();
        const auto q = search.getText().trim();
        for (auto& m : sh.proc.mounted())
        {
            if (crateFilter != nullptr && m.image.get() != crateFilter) continue;
            if (familyFilter != "ALL" && family (*m.image) != familyFilter) continue;
            for (int i = 0; i < (int) m.image->programs.size(); ++i)
            {
                const auto& pr = m.image->programs[(size_t) i];
                if (q.isNotEmpty() && ! pr.name.containsIgnoreCase (q) && ! pr.folder.containsIgnoreCase (q) && ! juce::String ("program").containsIgnoreCase (q)) continue;
                rows.push_back ({ m.image.get(), -1, i });
            }
            for (int i = 0; i < (int) m.image->samples.size(); ++i)
            {
                const auto& s = m.image->samples[(size_t) i];
                if (q.isNotEmpty() && ! s.name.containsIgnoreCase (q) && ! s.folder.containsIgnoreCase (q)) continue;
                rows.push_back ({ m.image.get(), i });
            }
        }
        for (auto* c : chips) c->setToggleState (c->getButtonText() == familyFilter, juce::dontSendNotification);
        rowsBox.updateContent(); rowsBox.repaint();
        refreshPreview();
        repaint();
    }

    void refreshPreview()
    {
        const bool prog = sh.program() != nullptr;
        loadB.setButtonText (prog ? juce::String ("LOAD PROGRAM -> KEYS") : "LOAD TO PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2));
        folderB.setButtonText (prog ? "CLEAR PROGRAM" : "LOAD FOLDER -> PADS 1-16");
        auditionB.setEnabled (! prog);
        zoneB.setEnabled (! prog);
        const bool parts = prog && ! sh.program()->parts.empty();          // a performance: its parts are listed there instead
        wave.emptyText = parts ? juce::String() : prog ? "PROGRAM: PLAY IT IN KEYS MODE" : "SELECT A SAMPLE";
        const auto* s = sh.sample();
        juce::String error;
        if (s != nullptr && sh.image->load (*s, previewAudio, error)) wave.set (&previewAudio, s->loopStart, s->loopEnd);
        else wave.set (nullptr, -1, -1);
        preview.repaint();
    }

    void paint (juce::Graphics&) override {}
    void paintOverChildren (juce::Graphics& g) override
    {
        auto stat = filterBar.getBounds().reduced (10, 0);
        int total = 0;
        for (auto& m : sh.proc.mounted()) total += (int) m.image->samples.size();
        lcdText (g, "MOUNTED " + juce::String (sh.proc.mounted().size()) + " IMAGES - " + juce::String (total) + " SAMPLES - "
                      + juce::String (rows.size()) + " SHOWN", stat, col::titleBar, 18.0f, juce::Justification::centredRight);

        if (const auto* pr = sh.program(); pr != nullptr && ! pr->parts.empty())
        {
            // A performance: each part that plays, with its patch, MIDI channel and key range
            auto r = getLocalArea (&preview, wave.getBoundsInParent()).reduced (8, 6);
            const int rowsFit = r.getHeight() / 16;
            const int n = (int) pr->parts.size();
            const int shown = n <= rowsFit ? n : rowsFit - 1;
            for (int i = 0; i < shown; ++i)
            {
                const auto& part = pr->parts[(size_t) i];
                auto row = r.removeFromTop (16);
                lcdText (g, "CH" + juce::String (part.channel) + " " + noteName (part.loKey) + ".." + noteName (part.hiKey),
                         row.removeFromRight (110), col::dim, 15.0f, juce::Justification::centredRight);
                lcdText (g, part.patch.toUpperCase(), row, col::cyan, 15.0f);
            }
            if (shown < n) lcdText (g, "+" + juce::String (n - shown) + " MORE PARTS - ALL ON LAYERS", r.removeFromTop (16), col::dim, 15.0f);
        }

        auto lcd = previewInfoArea();
        lcdBox (g, lcd.toFloat());
        auto r = lcd.reduced (10, 6);
        auto line = [&] (const juce::String& t, juce::Colour c) { lcdText (g, t, r.removeFromTop (20), c, 19.0f); };
        if (const auto* pr = sh.program())
        {
            int lo = 127, hi = 0, vsplit = 0;
            for (auto& z : pr->zones) { lo = juce::jmin (lo, z.loKey); hi = juce::jmax (hi, z.hiKey); vsplit += (z.loVel > 1 || z.hiVel < 127) ? 1 : 0; }
            line ("PROGRAM " + pr->name.toUpperCase(), col::amber);
            line (sh.imageFile (sh.image).getFileName().toUpperCase() + " - " + family (*sh.image), col::cyan);
            if (! pr->parts.empty())
            {
                juce::Array<int> chans;
                for (auto& part : pr->parts) chans.addIfNotAlreadyThere (part.channel);
                chans.sort();
                juce::StringArray cs;
                for (int c : chans) cs.add (juce::String (c));
                line (juce::String ((int) pr->parts.size()) + " PARTS ON CH " + cs.joinIntoString (",") + " - " + juce::String ((int) pr->zones.size()) + " ZONES",
                      col::cyan);
            }
            else line (juce::String ((int) pr->zones.size()) + " ZONES - " + noteName (lo) + " TO " + noteName (hi), col::cyan);
            line (vsplit > 0 ? juce::String (vsplit) + " VELOCITY-SPLIT ZONES" : juce::String ("NO VELOCITY SPLITS"), col::cyan);
            if (pr->note.isNotEmpty()) line (pr->note.toUpperCase(), col::dim);
        }
        else if (const auto* s = sh.sample())
        {
            line (s->name.toUpperCase(), col::amber);
            line (sh.imageFile (sh.image).getFileName().toUpperCase() + " - " + family (*sh.image), col::cyan);
            line (khz (s->rate) + (s->rightId.isNotEmpty() ? " STEREO" : " MONO") + " - ROOT " + noteName (s->root), col::cyan);
            line ((s->loopStart >= 0 ? "LOOP " + juce::String (s->loopStart) + "-" + juce::String (s->loopEnd) : juce::String ("ONE-SHOT"))
                    + " - " + juce::String (s->frames / s->rate, 2) + " S", col::cyan);
            if (s->note.isNotEmpty()) line (s->note.toUpperCase(), col::dim);
        }
        else line ("NO SAMPLE SELECTED", col::dim);

        g.setColour (col::titleBar);
        g.setFont (Fonts::text (11.0f));
        juce::String foot = "Read straight from the disk sectors. Nothing is written to your drive.";
        if (sh.image != nullptr && ! sh.image->notes.isEmpty())
            foot = sh.image->format + ". " + juce::String (sh.image->notes.size()) + " note(s): " + sh.image->notes[0];
        else if (sh.image != nullptr) foot = sh.image->format + ". " + foot;
        g.drawFittedText (foot, preview.getBounds().reduced (8).removeFromBottom (44), juce::Justification::topLeft, 3);

        auto cr = crates.getBounds();
        if (sh.proc.mounted().empty())
            lcdText (g, "+ DROP IMAGES HERE", cr.reduced (18, 0).withTrimmedTop (60).removeFromTop (20), col::dim);
    }

    juce::Rectangle<int> previewInfoArea() const
    {
        auto r = preview.getBounds().reduced (8).withTrimmedTop (20);
        r.removeFromTop (126);
        return r.removeFromTop (120);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        filterBar.setBounds (r.removeFromTop (44)); r.removeFromTop (8);
        crates.setBounds (r.removeFromLeft (250)); r.removeFromLeft (8);
        preview.setBounds (r.removeFromRight (300)); r.removeFromRight (8);
        table.setBounds (r);

        auto f = filterBar.getLocalBounds().reduced (8, 7);
        searchLabel.setBounds (f.removeFromLeft (60));
        search.setBounds (f.removeFromLeft (200)); f.removeFromLeft (16);
        for (auto* c : chips) { c->setBounds (f.removeFromLeft (c->getButtonText().length() * 9 + 26)); f.removeFromLeft (6); }

        auto c = crates.content();
        auto cb = c.removeFromBottom (30); c.removeFromBottom (6);
        crateList.setBounds (c.reduced (6, 6));
        mountB.setBounds (cb.removeFromLeft (cb.getWidth() / 2 - 3)); cb.removeFromLeft (6); unmountB.setBounds (cb);

        rowsBox.setBounds (table.getLocalBounds().reduced (8));

        auto p = preview.content();
        wave.setBounds (p.removeFromTop (120));
        p.removeFromTop (126);
        p.removeFromBottom (48);
        auto b = p.removeFromBottom (4 * 34 + 3 * 6);
        auto top = b.removeFromTop (34);
        {
            const int w = (top.getWidth() - 12) / 3;
            auditionB.setBounds (top.removeFromLeft (w + 20)); top.removeFromLeft (6);
            autoB.setBounds (top.removeFromLeft (w - 20)); top.removeFromLeft (6);
            stopB.setBounds (top);
        }
        b.removeFromTop (6); loadB.setBounds (b.removeFromTop (34));
        b.removeFromTop (6); folderB.setBounds (b.removeFromTop (34));
        b.removeFromTop (6); zoneB.setBounds (b.removeFromTop (34));
    }
    void addToLayers()                              // + ZONE IN LAYERS: the selected sample joins the program on the keys
    {
        const auto* s = sh.sample();
        if (s == nullptr) { sh.say ("select a sample first"); return; }
        juce::String error;
        const int z = sh.proc.addZoneFromDisk (*sh.image, *s, error);
        if (z < 0) { sh.say ("could not add a zone: " + error); return; }
        const auto& zone = sh.proc.zoneList()[(size_t) z];
        sh.say (s->name + " -> zone " + juce::String (z + 1) + " of " + sh.proc.programName() + " on "
                + juce::MidiMessage::getMidiNoteName (zone.loKey, true, true, 4) + " - LAYERS to move it");
        sh.notify();
    }

    void paintCrate (int row, juce::Graphics& g, int w, int h, bool)
    {
        if (row >= (int) crateRows.size()) return;
        const auto& c = crateRows[(size_t) row];
        const bool sel = c.img == crateFilter && (c.img != nullptr || c.header == "ALL IMAGES");
        if (sel) g.fillAll (col::lcdLine);
        if (c.img == nullptr) lcdText (g, c.header, { 0, 0, w, h }, col::amber);
        else lcdText (g, "  > " + sh.imageFile (c.img).getFileName().toUpperCase(), { 0, 0, w, h }, sel ? col::amber : col::cyan);
    }
    void crateClicked (int row)
    {
        if (row >= (int) crateRows.size()) return;
        const auto& c = crateRows[(size_t) row];
        if (c.img != nullptr || c.header == "ALL IMAGES") { crateFilter = c.img; rebuild(); }
    }

    // sample table
    int getNumRows() override { return (int) rows.size(); }
    void paintRowBackground (juce::Graphics& g, int row, int, int, bool selected) override
    {
        if (row < (int) rows.size() && isCurrent (rows[(size_t) row]))
            g.fillAll (col::amber);
        else if (selected) g.fillAll (col::lcdLine);
    }
    void paintCell (juce::Graphics& g, int row, int column, int w, int h, bool) override
    {
        if (row >= (int) rows.size()) return;
        const auto& [img, si, pi] = rows[(size_t) row];
        const bool cur = isCurrent (rows[(size_t) row]);
        juce::String t;
        if (pi >= 0)
        {
            const auto& pr = img->programs[(size_t) pi];
            int lo = 127, hi = 0;
            for (auto& z : pr.zones) { lo = juce::jmin (lo, z.loKey); hi = juce::jmax (hi, z.hiKey); }
            switch (column)
            {
                case 1: t = "[P] " + pr.name.toUpperCase(); break;
                case 2: t = sh.imageFile (img).getFileName().toUpperCase(); break;
                case 3: t = pr.folder.toUpperCase(); break;
                case 4: t = family (*img); break;
                case 5: t = juce::String ((int) pr.zones.size()) + " ZN"; break;
                case 7: t = noteName (lo); break;
                case 8: t = noteName (hi); break;
                default: t = "--"; break;
            }
            lcdText (g, t, { 8, 0, w - 8, h }, cur ? col::lcd : col::amber, 18.0f);
            return;
        }
        const auto& s = img->samples[(size_t) si];
        switch (column)
        {
            case 1: t = s.name.toUpperCase(); break;
            case 2: t = sh.imageFile (img).getFileName().toUpperCase(); break;
            case 3: t = s.folder.toUpperCase(); break;
            case 4: t = family (*img); break;
            case 5: t = khz (s.rate); break;
            case 6: t = s.loopStart >= 0 ? "YES" : "--"; break;
            case 7: t = noteName (s.root); break;
            case 8: t = juce::String (s.frames / s.rate, 2) + "S"; break;
            default: break;
        }
        lcdText (g, t, { 8, 0, w - 8, h }, cur ? col::lcd : col::cyan, 18.0f);
    }
    void cellClicked (int row, int, const juce::MouseEvent&) override { chose (row); }
    void chose (int row)
    {
        if (row >= (int) rows.size()) return;
        const auto& r = rows[(size_t) row];
        sh.image = r.img;
        sh.programId = r.program >= 0 ? r.img->programs[(size_t) r.program].id : juce::String();
        sh.sampleId = r.program >= 0 ? juce::String() : r.img->samples[(size_t) r.sample].id;
        sh.notify();
        if (Prefs::get().autoAudition())
            if (auto* s = sh.sample()) sh.proc.audition (*sh.image, *s);           // AUTO: selecting plays it
    }
    void selectedRowsChanged (int row) override                                   // arrow keys: same as a click
    {
        if (row < 0 || juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) return;   // a click arrives as cellClicked
        chose (row);
    }
    bool isCurrent (const Row& r) const
    {
        if (r.img != sh.image) return false;
        return r.program >= 0 ? r.img->programs[(size_t) r.program].id == sh.programId
                              : r.img->samples[(size_t) r.sample].id == sh.sampleId;
    }
    void cellDoubleClicked (int row, int col, const juce::MouseEvent& e) override
    {
        cellClicked (row, col, e);
        if (sh.program() != nullptr) loadB.triggerClick();          // a program loads; a sample auditions
        else if (auto* s = sh.sample(); s != nullptr && ! Prefs::get().autoAudition()) sh.proc.audition (*sh.image, *s);
    }
    juce::var getDragSourceDescription (const juce::SparseSet<int>& sel) override
    {
        if (sel.isEmpty() || sel[0] >= (int) rows.size()) return {};
        const auto& r = rows[(size_t) sel[0]];
        if (r.program >= 0) return {};
        return dragFor (sh, *r.img, r.img->samples[(size_t) r.sample]);
    }
};

} // namespace

// ================================================================ CHOP page (design/Chop.dc.html)
// Slices the selected pad's sample by transient, beat grid or by hand, then sends the slices to pads.
// Chord-change, note-onset, stem and tonal-split slicing from the canvas need analysis not built yet.

struct ChopPage : juce::Component
{
    Shared& sh;
    Panel top { "SLICE BY" }, view { "SLICES" }, map { "SLICE MAP" }, actions { "SEND" };
    Waveform wave;
    juce::OwnedArray<juce::TextButton> modeB, countB, sensB;
    juce::TextButton auditionB { "> AUDITION SLICE" }, sendB { "SEND SLICES TO PADS" }, undoB { "UNDO" };
    std::vector<int> marks;                 // sample positions
    int mode = 0, gridCount = 8, sensIndex = 1, sel = 0, dragging = -1, firstPad = 0;
    juce::String sourceKey;
    static constexpr float sensValues[] = { 0.25f, 0.5f, 0.8f };

    explicit ChopPage (Shared& s) : sh (s)
    {
        for (auto* p : { &top, &view, &map, &actions }) addAndMakeVisible (p);
        view.addAndMakeVisible (wave);
        int i = 0;
        for (auto* name : { "TRANSIENT", "BEAT GRID", "MANUAL" })
        {
            auto* b = modeB.add (new juce::TextButton (name));
            b->onClick = [this, i] { mode = i; if (mode < 2) analyse(); update(); };
            top.addAndMakeVisible (b); ++i;
        }
        i = 0;
        for (int c : { 4, 8, 16 })
        {
            auto* b = countB.add (new juce::TextButton (juce::String (c)));
            b->onClick = [this, c] { gridCount = c; mode = 1; analyse(); update(); };
            top.addAndMakeVisible (b);
        }
        for (auto* name : { "LOW", "MED", "HIGH" })
        {
            auto* b = sensB.add (new juce::TextButton (name));
            b->onClick = [this, i] { sensIndex = i; mode = 0; analyse(); update(); };
            top.addAndMakeVisible (b); ++i;
        }
        for (auto* b : { &auditionB, &sendB, &undoB }) actions.addAndMakeVisible (b);
        sendB.getProperties().set ("hot", true);
        auditionB.onClick = [this] { audition(); };
        sendB.onClick = [this] { send(); };
        undoB.onClick = [this] { PadWave::undo (sh); };
        wave.emptyText = "SELECT A LOADED PAD ON THE ENGINE PAGE TO CHOP IT";
        wave.caption = "CLICK: SELECT + PLAY   DRAG: MOVE MARKER   DOUBLE-CLICK: ADD   ALT-CLICK: REMOVE";
        wave.onMouse = [this] (const juce::MouseEvent& e, float f, int phase) { mouse (e, f, phase); };
        refresh();
    }

    const Sector9Processor::Source& source() const { return sh.proc.padSource (sh.pad); }
    int length() const { return source().audio.getNumSamples(); }

    void analyse()
    {
        const auto& src = source();
        if (src.empty()) { marks.clear(); return; }
        marks = mode == 1 ? chop::grid (length(), gridCount)
                          : chop::transients (src.audio, src.rate, sensValues[sensIndex], Sector9Processor::numPads);
        sel = juce::jlimit (0, (int) marks.size() - 1, sel);
    }
    void refresh()            // the pad or its sample changed: slice again (manual markers are kept per sample)
    {
        const auto& src = source();
        const auto key = juce::String (sh.pad) + "|" + src.origin + "|" + juce::String (length());
        if (key != sourceKey) { sourceKey = key; sel = 0; if (mode == 2) mode = 0; analyse(); }
        update();
    }
    void update()
    {
        const auto& src = source();
        for (int i = 0; i < modeB.size(); ++i) modeB[i]->setToggleState (i == mode, juce::dontSendNotification);
        for (int i = 0; i < countB.size(); ++i) countB[i]->setToggleState (mode == 1 && countB[i]->getButtonText().getIntValue() == gridCount, juce::dontSendNotification);
        for (int i = 0; i < sensB.size(); ++i) sensB[i]->setToggleState (mode == 0 && i == sensIndex, juce::dontSendNotification);
        wave.set (src.empty() ? nullptr : &src.audio, -1, -1);
        wave.marks.clear();
        for (int m : marks) wave.marks.push_back ((float) m / juce::jmax (1, length()));
        wave.selected = sel;
        top.aside = src.empty() ? juce::String ("NO SAMPLE")
                                : "PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2) + " - " + src.name.toUpperCase() + " - "
                                  + juce::String (length() / src.rate, 2) + " S - " + juce::String ((int) marks.size()) + " SLICES";
        view.aside = sel < (int) marks.size() && ! src.empty()
                   ? "SLICE " + juce::String (sel + 1).paddedLeft ('0', 2) + "  " + juce::String (marks[(size_t) sel]) + "-"
                     + juce::String (chop::sliceEnd (marks, (size_t) sel, length())) : juce::String();
        const int n = juce::jmin ((int) marks.size(), Sector9Processor::numPads);
        sendB.setButtonText (n > 0 ? "SEND " + juce::String (n) + " SLICES TO PADS 1-" + juce::String (n) : juce::String ("SEND SLICES TO PADS"));
        sendB.setEnabled (n > 0);
        auditionB.setEnabled (n > 0);
        undoB.setEnabled (sh.proc.undoName().isNotEmpty());
        repaint();
    }

    int sliceAt (float f) const
    {
        const int pos = (int) (f * length());
        int k = 0;
        while (k + 1 < (int) marks.size() && marks[(size_t) k + 1] <= pos) ++k;
        return k;
    }
    void mouse (const juce::MouseEvent& e, float f, int phase)
    {
        if (marks.empty()) return;
        const int pos = (int) (f * length());
        const int near = (int) (8.0f / juce::jmax (1.0f, wave.inner().getWidth()) * length());
        if (phase == 3)                                           // add a marker
        {
            if (std::none_of (marks.begin(), marks.end(), [&] (int m) { return std::abs (m - pos) < near; }) && (int) marks.size() < Sector9Processor::numPads)
            {
                marks.push_back (pos); std::sort (marks.begin(), marks.end());
                mode = 2; sel = sliceAt (f);
            }
            update(); return;
        }
        if (phase == 0)
        {
            dragging = -1;
            for (size_t k = 1; k < marks.size(); ++k)             // the first marker stays at 0
                if (std::abs (marks[k] - pos) < near) dragging = (int) k;
            if (dragging > 0 && e.mods.isAltDown())                // remove
            {
                marks.erase (marks.begin() + dragging); dragging = -1; mode = 2;
                sel = juce::jlimit (0, (int) marks.size() - 1, sel); update(); return;
            }
            if (dragging < 0) { sel = sliceAt (f); update(); audition(); }
            return;
        }
        if (phase == 1 && dragging > 0)
        {
            const int lo = marks[(size_t) dragging - 1] + 64;
            const int hi = dragging + 1 < (int) marks.size() ? marks[(size_t) dragging + 1] - 64 : length() - 64;
            marks[(size_t) dragging] = juce::jlimit (lo, juce::jmax (lo, hi), pos);
            mode = 2;
            update();
        }
        if (phase == 2) dragging = -1;
    }
    void audition()
    {
        if (marks.empty() || source().empty()) return;
        sh.proc.auditionSource (Sector9Processor::slice (source(), marks[(size_t) sel], chop::sliceEnd (marks, (size_t) sel, length()), sel + 1));
    }
    void send()
    {
        if (marks.empty()) return;
        const auto name = source().name;
        const int n = sh.proc.chopToPads (source(), marks, 0);
        sh.say (juce::String (n) + " slices of " + name + " -> pads 1-" + juce::String (n) + " (undo puts the pads back)");
        sh.notify();
    }

    void layoutCells()          // slice map: 2 rows of 8, like the pads
    {
        auto c = map.getBounds().reduced (8).withTrimmedTop (22);
        const int cols = 8, w = (c.getWidth() - 7 * 4) / cols, h = (c.getHeight() - 4) / 2;
        for (int k = 0; k < Sector9Processor::numPads; ++k)
            mapCells[(size_t) k] = juce::Rectangle<int> (c.getX() + (k % cols) * (w + 4), c.getY() + (k / cols) * (h + 4), w, h);
    }
    void paintOverChildren (juce::Graphics& g) override
    {
        for (int k = 0; k < Sector9Processor::numPads; ++k)
        {
            const auto r = mapCells[(size_t) k];
            if (r.isEmpty()) continue;
            const bool used = k < (int) marks.size(), on = k == sel && used;
            bevel (g, r.toFloat(), on ? col::orange : (used ? col::button : col::panel), col::buttonLight, col::chassisDark, used);
            g.setColour (col::ink);
            g.setFont (Fonts::label (10.0f));
            g.drawText ("PAD " + juce::String (k + 1).paddedLeft ('0', 2), r.reduced (6, 4), juce::Justification::topLeft);
            if (! used) continue;
            const auto& src = source();
            const int len = chop::sliceEnd (marks, (size_t) k, length()) - marks[(size_t) k];
            lcdText (g, "S" + juce::String (k + 1).paddedLeft ('0', 2), r.reduced (6, 4).removeFromBottom (18), col::ink, 18.0f);
            g.setFont (Fonts::text (10.0f));
            g.drawText (juce::String (len / juce::jmax (1.0, src.rate), 2) + " S", r.reduced (6, 4), juce::Justification::bottomRight);
        }
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.0f));
        g.drawFittedText ("CHOPS ARE MARKERS ONLY - SOURCE FILE UNTOUCHED.\nSAVED SESSIONS CUT THE SAME SLICES FROM THE ORIGINAL.",
                          actions.getBounds().reduced (10).removeFromBottom (28), juce::Justification::centredLeft, 2);
    }
    void mouseDown (const juce::MouseEvent& e) override       // click a slice map cell to select and play it
    {
        for (int k = 0; k < (int) marks.size() && k < Sector9Processor::numPads; ++k)
            if (mapCells[(size_t) k].contains (e.getPosition())) { sel = k; update(); audition(); }
    }
    std::array<juce::Rectangle<int>, Sector9Processor::numPads> mapCells {};

    void resized() override
    {
        auto r = getLocalBounds();
        top.setBounds (r.removeFromTop (64)); r.removeFromTop (8);
        auto bottom = r.removeFromBottom (210); r.removeFromTop (0);
        view.setBounds (r.withTrimmedBottom (8));
        actions.setBounds (bottom.removeFromRight (330)); bottom.removeFromRight (8);
        map.setBounds (bottom);
        wave.setBounds (view.content());

        auto t = top.content();
        for (auto* b : modeB) { b->setBounds (t.removeFromLeft (104)); t.removeFromLeft (6); }
        t.removeFromLeft (24);
        for (auto* b : countB) { b->setBounds (t.removeFromLeft (44)); t.removeFromLeft (4); }
        t.removeFromLeft (24);
        for (auto* b : sensB) { b->setBounds (t.removeFromLeft (60)); t.removeFromLeft (4); }

        auto a = actions.content();
        auditionB.setBounds (a.removeFromTop (34)); a.removeFromTop (8);
        sendB.setBounds (a.removeFromTop (40)); a.removeFromTop (8);
        undoB.setBounds (a.removeFromTop (30).removeFromLeft (100));
        layoutCells();
    }
};

// ================================================================ PRINT page (design/Print.dc.html)
// Resample a pad through the selected machine into a new pad and a WAV file; print again for the next
// generation. Measured: the bandwidth holding 99 % of the energy, before and after.

double bandwidth99 (const juce::AudioBuffer<float>& a, double rate)
{
    constexpr int order = 12, size = 1 << order;
    if (a.getNumSamples() == 0) return 0.0;
    juce::dsp::FFT fft (order);
    std::vector<float> buf (2 * size);
    std::vector<double> energy (size / 2 + 1, 0.0);
    const int hop = size / 2, n = a.getNumSamples();
    int frames = 0;
    for (int start = 0; start == 0 || (start + size <= n && frames < 200); start += hop, ++frames)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        for (int i = 0; i < size && start + i < n; ++i)
        {
            float s = 0; for (int c = 0; c < a.getNumChannels(); ++c) s += a.getSample (c, start + i);
            buf[(size_t) i] = s * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * i / (size - 1)));
        }
        fft.performFrequencyOnlyForwardTransform (buf.data());
        for (int k = 0; k <= size / 2; ++k) energy[(size_t) k] += (double) buf[(size_t) k] * buf[(size_t) k];
    }
    double total = 0; for (double e : energy) total += e;
    if (total <= 0.0) return 0.0;
    double run = 0;
    for (int k = 0; k <= size / 2; ++k) if ((run += energy[(size_t) k]) >= 0.99 * total) return k * rate / size;
    return rate / 2;
}

struct PrintPage : juce::Component, juce::ListBoxModel
{
    Shared& sh;
    Panel source { "SOURCE PAD" }, view { "BEFORE / AFTER" }, measure { "MEASURED" }, history { "HISTORY" };
    juce::OwnedArray<juce::TextButton> padB, rateB;
    juce::TextButton printB { "PRINT" }, passB { "+ PASS" }, folderB { "OPEN FOLDER" };
    Waveform before, after;
    juce::ListBox list { "prints", this };
    juce::Array<juce::File> files;
    int sourcePad = -1, lastPrint = -1, rateIndex = 0;
    double bwBefore = 0, bwAfter = 0;
    static constexpr double rates[] = { 44100.0, 48000.0, 96000.0 };

    explicit PrintPage (Shared& s) : sh (s)
    {
        for (auto* p : { &source, &view, &measure, &history }) addAndMakeVisible (p);
        for (int i = 0; i < Sector9Processor::numPads; ++i)
        {
            auto* b = padB.add (new juce::TextButton (juce::String (i + 1).paddedLeft ('0', 2)));
            b->onClick = [this, i] { sourcePad = i; lastPrint = -1; update(); };
            source.addAndMakeVisible (b);
        }
        for (int i = 0; i < 3; ++i)
        {
            auto* b = rateB.add (new juce::TextButton (khz (rates[i]).toUpperCase()));
            b->onClick = [this, i] { rateIndex = i; update(); };
            source.addAndMakeVisible (b);
        }
        for (auto* b : { &printB, &passB }) source.addAndMakeVisible (b);
        printB.getProperties().set ("hot", true);
        printB.onClick = [this] { print (sourcePad); };
        passB.setTooltip ("Print the last print again: one more generation through the machine");
        passB.onClick = [this] { if (lastPrint >= 0) print (lastPrint); };
        history.addAndMakeVisible (list);
        history.addAndMakeVisible (folderB);
        folderB.onClick = [this] { folder().createDirectory(); folder().startAsProcess(); };
        list.setRowHeight (20);
        list.setColour (juce::ListBox::backgroundColourId, col::lcd);
        before.emptyText = "PICK A LOADED SOURCE PAD";
        after.emptyText = "NOT PRINTED YET";
        view.addAndMakeVisible (before);
        view.addAndMakeVisible (after);
        history.screen = [this] { return list.getBounds().expanded (4); };
    }
    juce::File folder() const { return Prefs::get().printFolder (Sector9Processor::defaultPrintFolder()); }
    int targetFor (int from) const
    {
        for (int k = 1; k < Sector9Processor::numPads; ++k)
        {
            const int p = (from + k) % Sector9Processor::numPads;
            if (sh.proc.padSource (p).empty()) return p;
        }
        return -1;
    }
    void print (int from)
    {
        if (from < 0 || sh.proc.padSource (from).empty()) { sh.say ("pick a loaded source pad"); return; }
        const int to = targetFor (from);
        if (to < 0) { sh.say ("no empty pad for the print: clear one first (the source is never overwritten)"); return; }
        const auto r = sh.proc.printPad (from, to, folder(), rates[rateIndex]);
        if (! r.ok) { sh.say ("print failed: " + r.error); return; }
        lastPrint = r.pad;
        bwBefore = bandwidth99 (sh.proc.padSource (from).audio, sh.proc.padSource (from).rate);
        bwAfter = bandwidth99 (sh.proc.padSource (to).audio, sh.proc.padSource (to).rate);
        sh.say (sh.proc.padSource (to).name + " -> pad " + juce::String (to + 1) + ", " + r.file.getFileName() + " (undo removes it from the pad)");
        sh.notify();
    }
    void refresh()
    {
        if (sourcePad < 0 || sh.proc.padSource (sourcePad).empty()) sourcePad = sh.proc.padSource (sh.pad).empty() ? -1 : sh.pad;
        files = folder().findChildFiles (juce::File::findFiles, false, "*.wav");
        std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) { return a.getLastModificationTime() > b.getLastModificationTime(); });
        list.updateContent();
        update();
    }
    void update()
    {
        for (int i = 0; i < padB.size(); ++i)
        {
            padB[i]->setEnabled (! sh.proc.padSource (i).empty());
            padB[i]->setToggleState (i == sourcePad, juce::dontSendNotification);
        }
        for (int i = 0; i < rateB.size(); ++i) rateB[i]->setToggleState (i == rateIndex, juce::dontSendNotification);
        const int to = sourcePad >= 0 ? targetFor (sourcePad) : -1;
        printB.setButtonText (sourcePad < 0 ? juce::String ("PRINT") : "PRINT PAD " + juce::String (sourcePad + 1).paddedLeft ('0', 2)
                              + (to >= 0 ? " -> PAD " + juce::String (to + 1).paddedLeft ('0', 2) : juce::String (" (NO EMPTY PAD)")));
        printB.setEnabled (sourcePad >= 0 && to >= 0);
        passB.setEnabled (lastPrint >= 0 && to >= 0);
        const auto* src = sourcePad >= 0 ? &sh.proc.padSource (sourcePad) : nullptr;
        before.set (src != nullptr && ! src->empty() ? &src->audio : nullptr, src != nullptr ? src->loopStart : -1, src != nullptr ? src->loopEnd : -1);
        before.caption = src != nullptr && ! src->empty() ? "BEFORE  " + src->name.toUpperCase() + "  " + khz (src->rate) : juce::String();
        const auto* pr = lastPrint >= 0 ? &sh.proc.padSource (lastPrint) : nullptr;
        after.set (pr != nullptr && ! pr->empty() ? &pr->audio : nullptr, pr != nullptr ? pr->loopStart : -1, pr != nullptr ? pr->loopEnd : -1);
        after.caption = pr != nullptr && ! pr->empty() ? "AFTER  " + pr->name.toUpperCase() + "  PAD " + juce::String (lastPrint + 1).paddedLeft ('0', 2) : juce::String();
        repaint();
    }
    void paintOverChildren (juce::Graphics& g) override
    {
        auto r = measure.getBounds().reduced (8).withTrimmedTop (22);
        lcdBox (g, r.toFloat());
        r = r.reduced (10, 6);
        const auto& m = machines()[(size_t) (int) sh.proc.params.getRawParameterValue ("machine")->load()];
        auto line = [&] (const juce::String& s, juce::Colour c) { lcdText (g, s, r.removeFromTop (20), c, 18.0f); };
        line ("MACHINE " + juce::String (m.name).toUpperCase(), col::amber);
        line ((m.bits ? juce::String (m.bits) + "-BIT" : juce::String ("32F")) + "  " + (m.rate > 0 ? khz (m.rate).toUpperCase() : juce::String ("NATIVE RATE"))
              + "  " + (m.interp == Interp::hold ? "HOLD" : m.interp == Interp::linear ? "LINEAR" : "CUBIC"), col::cyan);
        line ("DRIVE +" + juce::String (sh.proc.params.getRawParameterValue ("drive")->load(), 1) + " DB  (ENGINE PAGE)", col::dim);
        r.removeFromTop (8);
        if (lastPrint >= 0)
        {
            line ("BANDWIDTH (99 % OF ENERGY)", col::amber);
            line ("BEFORE " + juce::String (bwBefore / 1000.0, 1) + " KHZ", col::cyan);
            line ("AFTER  " + juce::String (bwAfter / 1000.0, 1) + " KHZ", col::cyan);
        }
        else line ("PRINT TO MEASURE", col::dim);
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.0f));
        g.drawFittedText ("SOURCE PAD IS NEVER OVERWRITTEN - EVERY PRINT CAN BE UNDONE.\nPRINTED: DRIVE, RATE, BITS, INTERPOLATION, OUTPUT FILTER. NOT PRINTED: TUNE, LEVEL, PAN, ENVELOPE, FILTER.\n"
                          "A PRINT PLAYS THROUGH THE MACHINE AGAIN: CHOOSE CLEAN 32F TO HEAR IT AS PRINTED.",
                          source.getBounds().reduced (10).removeFromBottom (52), juce::Justification::bottomLeft, 4);
    }
    // history list: drag a print into the DAW
    int getNumRows() override { return files.size(); }
    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (row >= files.size()) return;
        if (selected) { g.setColour (col::lcdLine); g.fillRect (0, 0, w, h); }
        lcdText (g, files[row].getFileNameWithoutExtension().toUpperCase(), { 6, 0, w - 70, h }, selected ? col::amber : col::cyan, 18.0f);
        lcdText (g, files[row].getLastModificationTime().formatted ("%H:%M"), { w - 60, 0, 54, h }, col::dim, 18.0f, juce::Justification::centredRight);
    }
    juce::var getDragSourceDescription (const juce::SparseSet<int>& rows) override
    {
        if (rows.size() > 0 && rows[0] < files.size())
            juce::DragAndDropContainer::performExternalDragDropOfFiles ({ files[rows[0]].getFullPathName() }, false, this);
        return {};
    }
    juce::String getTooltipForRow (int) override { return "Drag a print into your DAW"; }

    void resized() override
    {
        auto r = getLocalBounds();
        auto left = r.removeFromLeft (330); r.removeFromLeft (8);
        auto right = r.removeFromRight (340); r.removeFromRight (8);
        source.setBounds (left);
        view.setBounds (r);
        measure.setBounds (right.removeFromTop (230)); right.removeFromTop (8);
        history.setBounds (right);

        auto s = source.content();
        const int w = (s.getWidth() - 3 * 6) / 4;
        for (int i = 0; i < padB.size(); ++i)
            padB[i]->setBounds (s.getX() + (i % 4) * (w + 6), s.getY() + (i / 4) * 40, w, 34);
        s.removeFromTop (4 * 40 + 10);
        auto rr = s.removeFromTop (30);
        for (auto* b : rateB) { b->setBounds (rr.removeFromLeft (w + 20)); rr.removeFromLeft (6); }
        s.removeFromTop (12);
        printB.setBounds (s.removeFromTop (44)); s.removeFromTop (8);
        passB.setBounds (s.removeFromTop (34));

        auto v = view.content();
        before.setBounds (v.removeFromTop (v.getHeight() / 2 - 4)); v.removeFromTop (8);
        after.setBounds (v);
        auto h = history.content();
        folderB.setBounds (h.removeFromBottom (30).removeFromLeft (120)); h.removeFromBottom (8);
        list.setBounds (h.reduced (4));
    }
};

// ================================================================ OUTPUTS page (design/Routing.dc.html)
// Click a cell to route a pad. Outputs past Out 1 work once the host enables them.

struct OutputsPage : juce::Component
{
    Shared& sh;
    Panel grid { "OUTPUTS - CLICK A CELL TO ROUTE" };
    explicit OutputsPage (Shared& s) : sh (s) { addAndMakeVisible (grid); grid.setInterceptsMouseClicks (false, false); }

    static constexpr int nameW = 190, cols = Sector9Processor::numPads + 1;   // AUTO, OUT 1..16
    juce::Rectangle<int> area() const { return grid.getBounds().reduced (10).withTrimmedTop (24).withTrimmedBottom (40); }
    int cellW() const { return (area().getWidth() - nameW - 90) / cols; }
    int rowH() const { return area().getHeight() / (Sector9Processor::numPads + 1); }
    juce::Rectangle<int> cell (int row, int c) const
    {
        auto a = area();
        return { a.getX() + nameW + c * cellW(), a.getY() + (row + 1) * rowH(), cellW() - 3, rowH() - 3 };
    }
    juce::Rectangle<int> chokeCell (int row) const { auto a = area(); return { a.getRight() - 84, a.getY() + (row + 1) * rowH(), 84, rowH() - 3 }; }
    bool busOn (int b) const { return b == 0 || (b < sh.proc.getBusCount (false) && sh.proc.getBus (false, b)->isEnabled()); }

    void paintOverChildren (juce::Graphics& g) override
    {
        auto a = area();
        g.setFont (Fonts::label (10.0f));
        g.setColour (col::ink);
        g.drawText ("PAD", a.getX(), a.getY(), nameW, rowH(), juce::Justification::centredLeft);
        for (int c = 0; c < cols; ++c)
        {
            g.setColour (c == 0 || busOn (c - 1) ? col::ink : col::inkSoft.withAlpha (0.6f));
            g.drawText (c == 0 ? juce::String ("AUTO") : juce::String (c), a.getX() + nameW + c * cellW(), a.getY(), cellW() - 3, rowH(), juce::Justification::centred);
        }
        g.setColour (col::ink);
        g.drawText ("CHOKE", a.getRight() - 84, a.getY(), 84, rowH(), juce::Justification::centred);
        for (int p = 0; p < Sector9Processor::numPads; ++p)
        {
            const auto& src = sh.proc.padSource (p);
            const int choice = (int) sh.proc.params.getRawParameterValue (Sector9Processor::padParam (p, "out"))->load();
            const int actual = sh.proc.padBus (p);
            auto label = juce::Rectangle<int> (a.getX(), cell (p, 0).getY(), nameW - 8, rowH() - 3);
            lcdBox (g, label.toFloat());
            lcdText (g, juce::String (p + 1).paddedLeft ('0', 2) + " " + (src.empty() ? juce::String ("--") : src.name.toUpperCase()),
                     label.reduced (6, 0), src.empty() ? col::dim : col::cyan, 17.0f);
            for (int c = 0; c < cols; ++c)
            {
                const auto r = cell (p, c).toFloat();
                const bool chosen = c == choice, sounding = c > 0 && c - 1 == actual && (choice == c || choice == 0);
                g.setColour (chosen ? (choice == 0 || busOn (c - 1) ? col::orange : col::amber.withAlpha (0.5f)) : col::button);
                g.fillRoundedRectangle (r, 2.0f);
                g.setColour (col::chassisDark);
                g.drawRoundedRectangle (r, 2.0f, 1.0f);
                if (sounding && ! chosen) { g.setColour (col::orange); g.fillEllipse (r.withSizeKeepingCentre (6, 6)); }   // Auto lands here
            }
            const int ch = (int) sh.proc.params.getRawParameterValue (Sector9Processor::padParam (p, "choke"))->load();
            const auto cr = chokeCell (p);
            bevel (g, cr.toFloat(), ch > 0 ? col::cyan : col::button, col::buttonLight, col::chassisDark, true);
            g.setColour (col::ink);
            g.drawText (ch > 0 ? "GROUP " + juce::String (ch) : juce::String ("--"), cr, juce::Justification::centred);
        }
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.0f));
        g.drawFittedText ("FILLED = CHOSEN OUTPUT. DOT = WHERE AUTO SENDS THE PAD NOW. A PAD ROUTED TO AN OUTPUT THE HOST HAS NOT ENABLED PLAYS ON OUT 1.\n"
                          "CLICK CHOKE TO STEP THROUGH GROUPS 1-8. VST3 / CLAP / AU MULTI-OUT: ENABLE THE PAD OUTPUTS IN YOUR DAW.",
                          grid.getBounds().reduced (12).removeFromBottom (30), juce::Justification::bottomLeft, 2);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        auto set = [&] (int pad, const char* what, float v)
        {
            auto* prm = sh.proc.params.getParameter (Sector9Processor::padParam (pad, what));
            prm->beginChangeGesture(); prm->setValueNotifyingHost (prm->convertTo0to1 (v)); prm->endChangeGesture();
        };
        for (int p = 0; p < Sector9Processor::numPads; ++p)
        {
            for (int c = 0; c < cols; ++c)
                if (cell (p, c).contains (e.getPosition())) { set (p, "out", (float) c); repaint(); return; }
            if (chokeCell (p).contains (e.getPosition()))
            {
                const int ch = (int) sh.proc.params.getRawParameterValue (Sector9Processor::padParam (p, "choke"))->load();
                set (p, "choke", (float) ((ch + 1) % (Sector9Processor::chokeGroups + 1)));
                repaint(); return;
            }
        }
    }
    void resized() override { grid.setBounds (getLocalBounds()); }
};

// ================================================================ PREFS page (design/Prefs.dc.html)

// LAYERS: the loaded program's zones on a key x velocity grid (design/Layers.dc.html, as far as the
// engine goes: no round-robin). Drag a zone's edges to change its key or velocity range, its middle to
// move it; the side panel steps root, tune, pan and level. Edits play at once, are saved with the session
// and never written to the disk; REVERT gives back the zones as read.
struct LayersPage : juce::Component, private juce::Timer
{
    Shared& sh;
    Panel gridP { "KEY x VELOCITY - DRAG EDGES TO RESIZE, MIDDLE TO MOVE" }, side { "ZONE" };
    juce::TextButton revertB { "REVERT TO DISK" }, auditionB { "> AUDITION" }, prevB { "<" }, nextB { ">" },
                     addB { "+ ZONE" }, deleteB { "DELETE" }, undoB { "UNDO" }, chanB { "ALL CHANNELS" },
                     anyB { "PARTS: OWN CHANNEL" };
    juce::OwnedArray<juce::TextButton> steps;
    int showChannel = 0;                          // 0 all zones; else only zones on this MIDI channel (and on any)
    int sel = 0, drag = 0, lastCount = -1, lastVersion = -1;       // drag: 0 none, 1 lo key, 2 hi key, 3 lo vel, 4 hi vel, 5 move
    juce::String lastProgram;                                      // another program with as many zones also refits the view
    disk::Zone dragFrom;
    juce::Point<int> dragAt;
    struct Row { const char* name; int field; double step; };
    static constexpr Row rows[] = { { "LO KEY", 0, 1 }, { "HI KEY", 1, 1 }, { "LO VEL", 2, 1 }, { "HI VEL", 3, 1 },
                                    { "ROOT", 4, 1 }, { "TUNE", 5, 1 }, { "FINE", 5, 0.01 }, { "PAN", 6, 0.1 }, { "LEVEL", 7, 1 },
                                    { "CHANNEL", 8, 1 }, { "RR GROUP", 9, 1 }, { "VEL FADE", 10, 1 }, { "FADE MID", 11, 4 },
                                    { "PLAY MODE", 12, 1 }, { "KEY FOLLOW", 13, 0.125 }, { "PAN MODE", 14, 1 } };
    static constexpr int rowH = 28;

    explicit LayersPage (Shared& s) : sh (s)
    {
        for (auto* c : { (juce::Component*) &gridP, (juce::Component*) &side }) { addAndMakeVisible (c); c->setInterceptsMouseClicks (false, true); }
        gridP.setInterceptsMouseClicks (false, false);
        for (auto* b : { &revertB, &auditionB, &prevB, &nextB, &addB, &deleteB, &undoB }) side.addAndMakeVisible (b);
        addChildComponent (chanB);
        addChildComponent (anyB);
        anyB.setTooltip ("Parts play on their own MIDI channels, or all of them on any channel (one keyboard plays the whole performance). Saved with the session.");
        anyB.onClick = [this]
        {
            auto* prm = sh.proc.params.getParameter ("partchannels");
            prm->setValueNotifyingHost (prm->getValue() > 0.5f ? 0.0f : 1.0f);
            showChannels();
            sh.say (anyChannel() ? "every part plays on any MIDI channel" : "each part plays on its own MIDI channel");
        };
        chanB.setTooltip ("Show the zones of one MIDI channel (a Roland performance plays each part on its own channel)");
        chanB.onClick = [this] { nextChannel(); };
        revertB.onClick = [this] { sh.proc.revertProgram(); sh.say ("zones back as on the disk (undo brings the edits back)"); update(); };
        addB.setTooltip ("Add a zone: a copy of the selected one, one for any sample of the program, or a sample from any disk");
        addB.onClick = [this] { addMenu(); };
        deleteB.setTooltip ("Delete the selected zone (a program keeps at least one)");
        deleteB.onClick = [this]
        {
            if (sh.proc.deleteZone (sel)) { sh.say ("zone " + juce::String (sel + 1) + " deleted"); sel = juce::jmin (sel, count() - 1); }
            else sh.say ("a program keeps at least one zone");
            update();
        };
        undoB.setTooltip ("Undo the last change (zones and pads share one undo list; Ctrl+Z)");
        undoB.onClick = [this] { PadWave::undo (sh); update(); };
        auditionB.onClick = [this] { audition(); };
        prevB.onClick = [this] { selectShown (-1); };
        nextB.onClick = [this] { selectShown (1); };
        for (int r = 0; r < (int) std::size (rows); ++r)
            for (int d : { -1, 1 })
            {
                auto* b = steps.add (new juce::TextButton (d < 0 ? "-" : "+"));
                b->onClick = [this, r, d] { step (r, d); };
                side.addAndMakeVisible (b);
            }
        startTimerHz (10);
    }
    int count() const { return (int) sh.proc.zoneList().size(); }
    std::vector<int> channelsUsed() const                     // the channels zones are set to, in order (0 = any)
    {
        std::vector<int> c;
        for (auto& z : sh.proc.zoneList()) if (std::find (c.begin(), c.end(), z.channel) == c.end()) c.push_back (z.channel);
        std::sort (c.begin(), c.end());
        return c;
    }
    bool shown (const disk::Zone& z) const { return showChannel == 0 || z.channel == 0 || z.channel == showChannel; }
    void showChannels()                                       // the channel button, when any zone is on its own channel
    {
        const auto used = channelsUsed();
        const bool any = used.size() > 1 || (! used.empty() && used[0] != 0);
        if (std::find (used.begin(), used.end(), showChannel) == used.end() && showChannel != 0)
        { showChannel = 0; chanB.setButtonText ("ALL CHANNELS"); }
        chanB.setVisible (any);
        anyB.setVisible (any);
        anyB.setButtonText (anyChannel() ? "PARTS: ANY CHANNEL" : "PARTS: OWN CHANNEL");
    }
    bool anyChannel() const { return sh.proc.params.getRawParameterValue ("partchannels")->load() > 0.5f; }
    void nextChannel()
    {
        std::vector<int> c;
        for (int ch : channelsUsed()) if (ch > 0) c.push_back (ch);
        const auto it = std::upper_bound (c.begin(), c.end(), showChannel);
        showChannel = it == c.end() ? 0 : *it;
        chanB.setButtonText (showChannel == 0 ? juce::String ("ALL CHANNELS") : "CHANNEL " + juce::String (showChannel));
        if (sel < count() && ! shown (sh.proc.zoneList()[(size_t) sel]))
            for (int i = 0; i < count(); ++i) if (shown (sh.proc.zoneList()[(size_t) i])) { sel = i; break; }
        repaint();
    }
    void select (int i) { if (count() > 0) { sel = (i + count()) % count(); repaint(); } }
    void selectShown (int d)
    {
        for (int k = 1; k <= count(); ++k)
        {
            const int i = ((sel + d * k) % count() + count()) % count();
            if (shown (sh.proc.zoneList()[(size_t) i])) { select (i); return; }
        }
    }
    void timerCallback() override
    {
        if (! isShowing()) return;
        if (count() != lastCount || sh.proc.programName() != lastProgram) update();
        else if (sh.proc.zonesVersion() != lastVersion) { lastVersion = sh.proc.zonesVersion(); showChannels(); repaint(); }
        undoB.setEnabled (sh.proc.undoName().isNotEmpty());
        deleteB.setEnabled (count() > 1);
        if (anyB.isVisible() && anyB.getButtonText().endsWith ("ANY CHANNEL") != anyChannel()) showChannels();
    }
    void addMenu()
    {
        if (count() == 0) return;
        addMenuItems().showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addB), [this, alive = sh.alive] (int r)
        {
            if (*alive) addChosen (r);
        });
    }
    juce::PopupMenu addMenuItems() const            // + ZONE: a copy of the selected zone, or a zone for any of the program's samples
    {
        juce::PopupMenu m;
        if (count() == 0) return m;
        m.addItem (1, "Copy of zone " + juce::String (sel + 1) + " (" + sh.proc.zoneSource (sel).name + ")");
        juce::PopupMenu samples;
        juce::StringArray seen;
        for (int d = 0; d < sh.proc.diskZoneCount(); ++d)            // each of the program's samples once
        {
            const auto& name = sh.proc.diskZoneSource (d).name;
            if (seen.contains (name)) continue;
            seen.add (name);
            samples.addItem (100 + d, name);
        }
        m.addSubMenu ("Zone for sample", samples);
        m.addItem (2, "Sample from any disk (LIBRARY)...");
        return m;
    }
    void addChosen (int r)                          // the + ZONE menu's result: 0 dismissed, 1 copy, 2 LIBRARY, 100 + disk zone
    {
        if (r == 0) return;
        if (r == 2)
        {
            if (sh.showPage) sh.showPage (1);
            sh.say ("select a sample on any disk, then + ZONE IN LAYERS");
            return;
        }
        const int z = r == 1 ? sh.proc.addZone (sel) : sh.proc.addZoneForSample (r - 100);
        if (z < 0) return;
        sel = z;
        sh.say ("zone " + juce::String (z + 1) + " added - drag it into place");
        update();
    }
    void update()
    {
        lastCount = count();
        lastVersion = sh.proc.zonesVersion();
        lastProgram = sh.proc.programName();
        sel = juce::jlimit (0, juce::jmax (0, count() - 1), sel);
        fitView();
        for (auto* c : side.getChildren()) c->setVisible (count() > 0);
        showChannels();
        repaint();
    }
    void visibilityChanged() override { if (isVisible()) update(); }

    int viewLo = 0, viewHi = 128;                 // keys shown: the program's range in whole octaves, fixed while dragging
    void fitView()
    {
        if (drag != 0) return;
        int lo = 127, hi = 0;
        for (auto& z : sh.proc.zoneList()) { lo = juce::jmin (lo, z.loKey); hi = juce::jmax (hi, z.hiKey); }
        if (lo > hi) { viewLo = 0; viewHi = 128; return; }
        viewLo = juce::jmax (0, (lo - 6) / 12 * 12);
        viewHi = juce::jmin (128, ((hi + 18) / 12) * 12);
        if (viewHi - viewLo < 36) viewHi = juce::jmin (128, viewLo + 36);
    }
    juce::Rectangle<int> plot() const { return gridP.getBounds().reduced (12).withTrimmedTop (22).withTrimmedLeft (30).withTrimmedBottom (40); }
    float xOf (int key) const { auto a = plot(); return (float) a.getX() + (float) a.getWidth() * (float) (key - viewLo) / (float) (viewHi - viewLo); }
    float yOf (int vel) const { auto a = plot(); return (float) a.getBottom() - (float) a.getHeight() * (float) vel / 128.0f; }
    juce::Rectangle<float> box (const disk::Zone& z) const
    {
        return juce::Rectangle<float>::leftTopRightBottom (xOf (z.loKey), yOf (z.hiVel + 1), xOf (z.hiKey + 1), yOf (z.loVel)).reduced (0.5f);
    }
    int keyAt (float x) const
    {
        auto a = plot();
        return juce::jlimit (0, 127, viewLo + (int) std::floor ((x - (float) a.getX()) * (float) (viewHi - viewLo) / (float) a.getWidth()));
    }
    int velAt (float y) const { auto a = plot(); return juce::jlimit (1, 127, (int) std::floor (((float) a.getBottom() - y) * 128.0f / (float) a.getHeight())); }

    void resized() override
    {
        auto b = getLocalBounds();
        side.setBounds (b.removeFromRight (300));
        b.removeFromRight (10);
        gridP.setBounds (b);
        {
            auto top = gridP.getBounds().reduced (12).removeFromTop (20);
            chanB.setBounds (top.removeFromRight (150));
            top.removeFromRight (6);
            anyB.setBounds (top.removeFromRight (170));
        }
        auto c = side.content().withTrimmedTop (92);
        auto nav = side.content().removeFromTop (24);
        prevB.setBounds (nav.removeFromLeft (28)); nextB.setBounds (nav.removeFromRight (28));
        for (int r = 0; r < (int) std::size (rows); ++r)
        {
            auto row = c.removeFromTop (rowH).reduced (0, 3);
            steps[2 * r + 1]->setBounds (row.removeFromRight (30));
            row.removeFromRight (4);
            steps[2 * r]->setBounds (row.removeFromRight (30));
        }
        c.removeFromTop (10);
        auditionB.setBounds (c.removeFromTop (30));
        c.removeFromTop (6);
        {
            auto row = c.removeFromTop (30);
            const int w = (row.getWidth() - 12) / 3;
            addB.setBounds (row.removeFromLeft (w)); row.removeFromLeft (6);
            deleteB.setBounds (row.removeFromLeft (w)); row.removeFromLeft (6);
            undoB.setBounds (row);
        }
        c.removeFromTop (6);
        revertB.setBounds (c.removeFromTop (30));
    }

    static juce::String keyText (int k) { return noteName (k) + " (" + juce::String (k) + ")"; }
    juce::String valueText (int r, const disk::Zone& z, int srcRoot) const
    {
        switch (r)
        {
            case 0: return keyText (z.loKey);
            case 1: return keyText (z.hiKey);
            case 2: return juce::String (z.loVel);
            case 3: return juce::String (z.hiVel);
            case 4: return z.root < 0 ? "SAMPLE " + noteName (srcRoot) : noteName (z.root);
            case 5: return (z.tune >= 0 ? "+" : "") + juce::String ((int) std::trunc (z.tune)) + " ST";
            case 6: return (z.tune >= 0 ? "+" : "-") + juce::String (juce::roundToInt (std::abs (z.tune - std::trunc (z.tune)) * 100.0)) + " CT";
            case 7: return std::abs (z.pan) < 0.005f ? juce::String ("C") : (z.pan < 0 ? "L" : "R") + juce::String (juce::roundToInt (std::abs (z.pan) * 100));
            case 8: return z.level <= 0.0f ? juce::String ("-INF") : juce::String (juce::Decibels::gainToDecibels (z.level), 1) + " DB";
            case 9: return z.channel == 0 ? juce::String ("ANY") : juce::String (z.channel);
            case 11: return z.velFade == 0 ? juce::String ("OFF") : z.velFade == 1 ? juce::String ("RISES WITH VEL") : juce::String ("FALLS WITH VEL");
            case 12: return z.velFade == 0 ? "(VEL " + juce::String (z.fadeMid) + ")" : "HALF AT VEL " + juce::String (z.fadeMid);
            case 13:
            {
                static const char* modes[] = { "AS THE SAMPLE", "LOOP IN RELEASE", "LOOP UNTIL RELEASE", "NO LOOP", "PLAY TO THE END" };
                return modes[juce::jlimit (0, 4, z.playMode)];
            }
            case 14:
                if (z.fixedPitch || std::abs (z.keyTrack) < 1e-9) return "FIXED PITCH";
                return juce::String (juce::roundToInt (z.keyTrack * 100.0)) + " %" + (std::abs (z.keyTrack - 1.0) < 1e-9 ? " (NORMAL)" : "");
            case 15:
            {
                static const char* modes[] = { "AS PAN ABOVE", "RANDOM PER HIT", "BY KEY, LOW LEFT", "BY KEY, LOW RIGHT", "ALTERNATE L / R" };
                return modes[juce::jlimit (0, 4, z.panMode)];
            }
            default:
            {
                if (z.rrGroup == 0) return "OFF";
                int n = 0;
                for (auto& o : sh.proc.zoneList()) n += o.rrGroup == z.rrGroup ? 1 : 0;
                return juce::String (z.rrGroup) + " - " + juce::String (n) + (n == 1 ? " ZONE" : " ZONES");
            }
        }
    }
    void step (int r, int d)
    {
        if (sel >= count()) return;
        auto z = sh.proc.zoneList()[(size_t) sel];
        const double s = rows[r].step * d;
        switch (rows[r].field)
        {
            case 0: z.loKey += d; break;
            case 1: z.hiKey += d; break;
            case 2: z.loVel += d; break;
            case 3: z.hiVel += d; break;
            case 4: z.root = (z.root < 0 ? sh.proc.zoneSource (sel).root : z.root) + d; break;
            case 5: z.tune = std::round ((z.tune + s) * 100.0) / 100.0; break;
            case 6: z.pan = (float) (std::round ((z.pan + s) * 10.0) / 10.0); break;
            case 8: z.channel = juce::jlimit (0, 16, z.channel + d); break;
            case 9: z.rrGroup = juce::jlimit (0, 16, z.rrGroup + d); break;
            case 10: z.velFade = (z.velFade + d + 3) % 3; break;                            // off, rises, falls
            case 11: z.fadeMid = juce::jlimit (1, 126, z.fadeMid + (int) s); break;
            case 12: z.playMode = (z.playMode + d + 5) % 5; break;
            case 13:                                                                       // fixed pitch is key follow 0
                z.keyTrack = juce::jlimit (-2.0, 2.0, std::round (((z.fixedPitch ? 0.0 : z.keyTrack) + s) * 8.0) / 8.0);
                z.fixedPitch = false;
                break;
            case 14: z.panMode = (z.panMode + d + 5) % 5; break;
            default: z.level = juce::Decibels::decibelsToGain (std::round (juce::Decibels::gainToDecibels (z.level, -60.0f)) + (float) s, -60.0f); break;
        }
        sh.proc.editZone (sel, z);
        repaint();
    }
    void audition()
    {
        if (sel >= count()) return;
        const auto& z = sh.proc.zoneList()[(size_t) sel];
        const int note = juce::jlimit (z.loKey, z.hiKey, z.root >= 0 ? z.root : sh.proc.zoneSource (sel).root);
        const int vel = (z.loVel + z.hiVel) / 2;
        const int ch = z.channel > 0 ? z.channel : 1;                       // a performance part sounds on its own channel
        sh.proc.keyboard.noteOn (ch, note, (float) vel / 127.0f);
        auto alive = sh.alive;
        auto* proc = &sh.proc;
        juce::Timer::callAfterDelay (1200, [alive, proc, note, ch] { if (*alive) proc->keyboard.noteOff (ch, note, 0.0f); });
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        const auto& zs = sh.proc.zoneList();
        auto a = plot();
        lcdBox (g, a.toFloat().expanded (4.0f));
        g.saveState();
        g.reduceClipRegion (a.expanded (24, 0).withTrimmedBottom (-24));
        g.setFont (Fonts::text (10.0f));
        for (int k = viewLo; k <= viewHi; ++k)                   // key lanes; octave lines and names
        {
            if (k % 12 != 0)
            {
                if (k < viewHi && juce::MidiMessage::isMidiNoteBlack (k))
                { g.setColour (col::lcdLine.withAlpha (0.25f)); g.fillRect (juce::Rectangle<float>::leftTopRightBottom (xOf (k), (float) a.getY(), xOf (k + 1), (float) a.getBottom())); }
                continue;
            }
            g.setColour (col::lcdLine);
            g.drawVerticalLine (juce::roundToInt (xOf (k)), (float) a.getY(), (float) a.getBottom());
            g.setColour (col::ink);
            g.drawText (noteName (k), juce::roundToInt (xOf (k)) - 20, a.getBottom() + 6, 40, 14, juce::Justification::centred);
        }
        for (int v : { 32, 64, 96, 127 })
        {
            g.setColour (col::lcdLine);
            g.drawHorizontalLine (juce::roundToInt (yOf (v)), (float) a.getX(), (float) a.getRight());
            g.setColour (col::ink);
            g.drawText (juce::String (v), a.getX() - 30, juce::roundToInt (yOf (v)) - 7, 24, 14, juce::Justification::centredRight);
        }
        g.setColour (col::ink);
        g.drawText ("VELOCITY", gridP.getX() + 6, a.getY() - 16, 80, 12, juce::Justification::left);
        for (int i = 0; i < (int) zs.size(); ++i)
        {
            const auto r = box (zs[(size_t) i]);
            const auto c = zs[(size_t) i].onRelease ? col::amber : col::cyan;
            if (! shown (zs[(size_t) i])) { g.setColour (col::dim.withAlpha (0.3f)); g.drawRect (r, 1.0f); continue; }   // another channel
            g.setColour (c.withAlpha (i == sel ? 0.45f : 0.16f));
            g.fillRect (r);
            g.setColour (c.withAlpha (i == sel ? 1.0f : 0.5f));
            g.drawRect (r, i == sel ? 2.0f : 1.0f);
            if (chanB.isVisible() && zs[(size_t) i].channel > 0 && r.getWidth() > 18 && r.getHeight() > 14 && i != sel)
            {
                g.setFont (Fonts::text (9.0f));
                g.drawText ("CH" + juce::String (zs[(size_t) i].channel), r.toNearestInt().reduced (2), juce::Justification::bottomRight, false);
            }
            if (zs[(size_t) i].rrGroup > 0 && r.getWidth() > 18 && r.getHeight() > 14)        // round-robin group
            {
                g.setColour (c);
                g.setFont (Fonts::text (11.0f));
                g.drawText ("RR" + juce::String (zs[(size_t) i].rrGroup), r.toNearestInt().reduced (2), juce::Justification::topRight, false);
            }
        }
        if (sel < (int) zs.size())
        {
            const auto r = box (zs[(size_t) sel]);
            lcdText (g, juce::String (sel + 1), r.toNearestInt().translated (4, 2).withSize (40, 16), col::titleText, 15.0f);
        }
        g.restoreState();
        if (zs.empty())
            lcdText (g, "NO PROGRAM LOADED - LOAD ONE FROM THE LIBRARY (AKAI, ENSONIQ, ROLAND)", a.reduced (20), col::dim, 20.0f, juce::Justification::centred);
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.0f));
        g.drawFittedText (sh.proc.programEdited() ? "EDITED: PLAYS NOW AND IS SAVED WITH THE SESSION. THE DISK IS NEVER WRITTEN."
                                                  : "AS READ FROM THE DISK. AMBER = KEY-UP (RELEASE) LAYER.",
                          gridP.getBounds().reduced (12).removeFromBottom (14), juce::Justification::left, 1);

        // side panel
        auto c = side.getBounds().reduced (8).withTrimmedTop (20);
        auto head = c.removeFromTop (24);
        lcdBox (g, head.reduced (34, 0).toFloat());
        lcdText (g, zs.empty() ? juce::String ("--") : "ZONE " + juce::String (sel + 1) + " / " + juce::String ((int) zs.size()),
                 head.reduced (40, 0), col::cyan, 18.0f, juce::Justification::centred);
        if (zs.empty()) return;
        const auto& z = zs[(size_t) sel];
        const auto& src = sh.proc.zoneSource (sel);
        auto info = c.removeFromTop (64).reduced (0, 4);
        lcdBox (g, info.toFloat());
        lcdText (g, src.name.toUpperCase(), info.reduced (6, 2).removeFromTop (20), col::cyan, 18.0f);
        lcdText (g, sh.proc.programName().toUpperCase(), info.reduced (6, 2).withTrimmedTop (20).removeFromTop (18), col::dim, 16.0f);
        lcdText (g, z.onRelease ? juce::String ("KEY-UP LAYER") : juce::String (src.rate / 1000.0, 1) + " KHZ", info.reduced (6, 2).withTrimmedTop (38),
                 col::dim, 16.0f);
        for (int r = 0; r < (int) std::size (rows); ++r)
        {
            auto row = c.removeFromTop (rowH).reduced (0, 3);
            g.setColour (col::ink);
            g.setFont (Fonts::label (10.0f));
            g.drawText (rows[r].name, row.removeFromLeft (58), juce::Justification::centredLeft);
            auto v = row.withTrimmedRight (70);
            lcdBox (g, v.toFloat());
            lcdText (g, valueText (r, z, src.root), v.reduced (6, 0), col::cyan, 17.0f);
        }
    }

    int hitTest (juce::Point<int> p, int& zone) const
    {
        const auto& zs = sh.proc.zoneList();
        constexpr float e = 5.0f;
        zone = -1;
        float best = 1e9f;
        for (int i = 0; i < (int) zs.size(); ++i)            // the smallest box under the mouse, the selected one first
        {
            const auto r = box (zs[(size_t) i]);
            if (! shown (zs[(size_t) i]) || ! r.expanded (e).contains (p.toFloat())) continue;
            const float area = r.getWidth() * r.getHeight() * (i == sel ? 0.0f : 1.0f);
            if (area < best) { best = area; zone = i; }
        }
        if (zone < 0) return 0;
        const auto r = box (zs[(size_t) zone]);
        const auto f = p.toFloat();
        if (std::abs (f.x - r.getX()) <= e) return 1;
        if (std::abs (f.x - r.getRight()) <= e) return 2;
        if (std::abs (f.y - r.getBottom()) <= e) return 3;
        if (std::abs (f.y - r.getY()) <= e) return 4;
        return 5;
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        int z;
        const int h = hitTest (e.getPosition(), z);
        setMouseCursor (h == 1 || h == 2 ? juce::MouseCursor::LeftRightResizeCursor : h == 3 || h == 4 ? juce::MouseCursor::UpDownResizeCursor
                        : h == 5 ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        int z;
        drag = hitTest (e.getPosition(), z);
        if (z < 0) return;
        sel = z;
        dragFrom = sh.proc.zoneList()[(size_t) z];
        dragAt = e.getPosition();
        sh.proc.beginZoneGesture (drag == 5 ? "move zone " + juce::String (z + 1) : "resize zone " + juce::String (z + 1));
        repaint();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (drag == 0 || sel >= count()) return;
        auto z = dragFrom;
        const int k = keyAt ((float) e.x), v = velAt ((float) e.y);
        switch (drag)
        {
            case 1: z.loKey = juce::jmin (k, z.hiKey); break;
            case 2: z.hiKey = juce::jmax (k, z.loKey); break;
            case 3: z.loVel = juce::jmin (v, z.hiVel); break;
            case 4: z.hiVel = juce::jmax (v, z.loVel); break;
            default:
            {
                const int dk = juce::jlimit (-z.loKey, 127 - z.hiKey, k - keyAt ((float) dragAt.x));
                const int dv = juce::jlimit (1 - z.loVel, 127 - z.hiVel, v - velAt ((float) dragAt.y));
                z.loKey += dk; z.hiKey += dk; z.loVel += dv; z.hiVel += dv;
            }
        }
        sh.proc.editZone (sel, z);
        repaint();
    }
    void mouseUp (const juce::MouseEvent&) override { drag = 0; sh.proc.endZoneGesture(); fitView(); repaint(); }
};

// PREAMP: the input drive stage (design/Preamp.dc.html). Shape and drive are the engine's own; the curve
// and the harmonics are computed from the same function the samples go through.
struct PreampPage : juce::Component, private juce::Timer
{
    Shared& sh;
    Panel stage { "INPUT STAGE - CLIP SHAPE" }, curveP { "TRANSFER CURVE - IN -> OUT" }, harmP { "HARMONICS ADDED - FULL-SCALE SINE" };
    juce::OwnedArray<Learnable<juce::TextButton>> shapeB;
    Knob drive;
    float shownDrive = -1.0f;
    int shownClip = -1;
    Harmonics harm;
    static constexpr const char* notes[] = { "tanh: rounds peaks evenly, odd harmonics, never passes full scale.",
                                             "a hard wall at full scale: flat tops, strong odd harmonics.",
                                             "lopsided: the negative half saturates early and lower, so even harmonics (2nd) appear; DC is blocked.",
                                             "a gentler tanh that sags slightly as it is pushed.",
                                             "folds back past the peak: bright, metallic when pushed." };

    explicit PreampPage (Shared& s)
        : sh (s), drive (s.proc.params, "drive", "DRIVE", col::orange, [] (double v) { return v <= 0.0 ? juce::String ("BYPASS") : "+" + juce::String (v, 1) + " DB"; })
    {
        for (auto* c : { &stage, &curveP, &harmP }) addAndMakeVisible (c);
        for (auto* c : { &curveP, &harmP }) c->setInterceptsMouseClicks (false, false);
        for (int i = 0; i < 5; ++i)
        {
            auto* b = shapeB.add (new Learnable<juce::TextButton> (clipNames[i]));
            b->onClick = [this, i] { auto* p = sh.proc.params.getParameter ("clip"); p->setValueNotifyingHost (p->convertTo0to1 ((float) i)); };
            b->learnable (sh.proc, [] { return juce::String ("clip"); });
            stage.addAndMakeVisible (b);
        }
        stage.addAndMakeVisible (drive);
        startTimerHz (10);
    }
    int clip() const { return (int) sh.proc.params.getRawParameterValue ("clip")->load(); }
    float driveDb() const { return sh.proc.params.getRawParameterValue ("drive")->load(); }
    void refresh()
    {
        if (clip() == shownClip && driveDb() == shownDrive) return;
        shownClip = clip(); shownDrive = driveDb();
        harm = preampHarmonics (shownDrive, (Clip) shownClip);
        for (int i = 0; i < shapeB.size(); ++i) shapeB[i]->setToggleState (i == shownClip, juce::dontSendNotification);
        repaint();
    }
    void timerCallback() override { if (isShowing()) refresh(); }
    void visibilityChanged() override { if (isVisible()) refresh(); }
    void resized() override
    {
        auto b = getLocalBounds();
        stage.setBounds (b.removeFromLeft (300)); b.removeFromLeft (10);
        harmP.setBounds (b.removeFromRight (330)); b.removeFromRight (10);
        curveP.setBounds (b);
        auto c = stage.content();
        for (auto* s : shapeB) { s->setBounds (c.removeFromTop (34).reduced (0, 3)); }
        c.removeFromTop (16);
        drive.setBounds (c.removeFromTop (110).withSizeKeepingCentre (110, 104));
    }
    void paint (juce::Graphics&) override {}
    void paintOverChildren (juce::Graphics& g) override
    {
        refresh();
        const float gain = juce::Decibels::decibelsToGain (shownDrive);
        const auto cl = (Clip) juce::jlimit (0, 4, shownClip);
        // shape note under the knob
        {
            auto c = stage.getBounds().reduced (10).withTrimmedTop (20 + 5 * 34 + 16 + 120);
            g.setColour (col::inkSoft);
            g.setFont (Fonts::text (11.0f));
            g.drawFittedText (juce::String (clipNames[(int) cl]) + ": " + notes[(int) cl] + "\n\n"
                              + (shownDrive <= 0.0f ? juce::String ("DRIVE AT 0 DB: THE PREAMP IS BYPASSED, WHATEVER THE SHAPE.")
                                                    : juce::String ("APPLIED WHEN A SAMPLE IS RENDERED FOR THE MACHINE, BEFORE ITS CONVERTER; CHANGING IT RE-RENDERS EVERY PAD.")),
                              c.removeFromTop (130), juce::Justification::topLeft, 8);
            const auto tag = learnTag (sh.proc, "clip");
            if (tag.isNotEmpty()) { g.setColour (col::amber); g.setFont (Fonts::label (10.0f)); g.drawText ("SHAPE - " + tag, c.removeFromTop (14), juce::Justification::left); }
        }
        // transfer curve
        auto a = curveP.getBounds().reduced (14).withTrimmedTop (22).withTrimmedBottom (26);
        a = a.withSizeKeepingCentre (juce::jmin (a.getWidth(), a.getHeight()), juce::jmin (a.getWidth(), a.getHeight()));
        lcdBox (g, a.toFloat().expanded (4.0f));
        auto px = [&] (float x) { return (float) a.getCentreX() + x * (float) a.getWidth() * 0.5f; };
        auto py = [&] (float y) { return (float) a.getCentreY() - y * (float) a.getHeight() * 0.45f; };
        g.setColour (col::lcdLine);
        g.drawHorizontalLine (juce::roundToInt (py (0.0f)), (float) a.getX(), (float) a.getRight());
        g.drawVerticalLine (juce::roundToInt (px (0.0f)), (float) a.getY(), (float) a.getBottom());
        for (float y : { -1.0f, 1.0f }) g.drawHorizontalLine (juce::roundToInt (py (y)), (float) a.getX(), (float) a.getRight());
        {
            juce::Path unity;
            unity.startNewSubPath (px (-1.0f), py (-1.0f)); unity.lineTo (px (1.0f), py (1.0f));
            juce::Path dashed;
            const float dash[] = { 5.0f, 5.0f };
            juce::PathStrokeType (1.0f).createDashedStroke (dashed, unity, dash, 2);
            g.setColour (col::dim);
            g.fillPath (dashed);
        }
        juce::Path curve;
        for (int i = 0; i <= 200; ++i)
        {
            const float x = -1.0f + (float) i / 100.0f;
            const float y = shownDrive > 0.0f ? preamp (x, gain, cl) : x;
            if (i == 0) curve.startNewSubPath (px (x), py (y)); else curve.lineTo (px (x), py (y));
        }
        g.setColour (col::cyan);
        g.strokePath (curve, juce::PathStrokeType (2.0f));
        g.setFont (Fonts::screen (17.0f));
        g.setColour (col::dim);
        g.drawText ("0 DBFS", a.getX() + 6, juce::roundToInt (py (1.0f)) - 18, 80, 16, juce::Justification::left);
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.0f));
        g.drawText ("DASHED = UNITY. LINES = FULL SCALE.", curveP.getBounds().reduced (14).removeFromBottom (14), juce::Justification::left);

        // harmonics
        auto h = harmP.getBounds().reduced (14).withTrimmedTop (22);
        auto readout = h.removeFromBottom (60);
        lcdBox (g, h.toFloat());
        auto bars = h.reduced (12, 10).withTrimmedBottom (18);
        const int n = 7, w = bars.getWidth() / n;
        for (int k = 1; k < 8; ++k)
        {
            const float db = harm.db[(size_t) k];
            const float frac = juce::jlimit (0.0f, 1.0f, (db + 80.0f) / 80.0f);        // -80 .. 0 dB
            auto col = bars.withX (bars.getX() + (k - 1) * w).withWidth (w).reduced (5, 0);
            auto bar = col.withTop (col.getBottom() - juce::roundToInt (frac * (float) col.getHeight()));
            g.setColour ((k + 1) % 2 == 0 ? col::cyan : col::amber);      // harmonic k + 1
            g.fillRect (bar);
            lcdText (g, "H" + juce::String (k + 1), col.translated (0, 18).removeFromBottom (16), col::dim, 15.0f, juce::Justification::centred);
            if (frac > 0.0f) lcdText (g, juce::String (juce::roundToInt (db)), bar.translated (0, -18).withHeight (16), col::titleText, 14.0f, juce::Justification::centred);
        }
        g.setColour (col::ink);
        g.setFont (Fonts::label (11.0f));
        g.drawText ("THD " + juce::String (harm.thd, 1) + " %", readout.removeFromTop (20), juce::Justification::left);
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.0f));
        g.drawFittedText ("DB AGAINST THE FUNDAMENTAL; BARS FROM -80 DB. CYAN = EVEN, AMBER = ODD.\n"
                          "THE SHAPES ARE VOICED BY EAR, NOT MEASURED FROM ANY SAMPLER'S INPUT.", readout, juce::Justification::topLeft, 3);
    }
};

// DAC: one machine model in detail (design/DAC.dc.html): its figures, what is confirmed, and a measured
// spectrum of a 1 kHz tone played 7 semitones up through it.
struct DacPage : juce::Component, private juce::Timer
{
    Shared& sh;
    Panel list { "MODEL" }, spec { "SETTINGS" }, scope { "SPECTRUM - 1 KHZ TONE PITCHED +7 ST" };
    juce::OwnedArray<Learnable<juce::TextButton>> modelB;
    std::map<int, Sector9Processor::ToneSpectrum> cache;
    int shown = -1;

    explicit DacPage (Shared& s) : sh (s)
    {
        for (auto* c : { &list, &spec, &scope }) addAndMakeVisible (c);
        for (auto* c : { &spec, &scope }) c->setInterceptsMouseClicks (false, false);
        for (int i = 0; i < (int) machines().size(); ++i)
        {
            auto* b = modelB.add (new Learnable<juce::TextButton> (juce::String (machines()[(size_t) i].name).toUpperCase()));
            b->onClick = [this, i] { auto* p = sh.proc.params.getParameter ("machine"); p->setValueNotifyingHost (p->convertTo0to1 ((float) i)); };
            b->learnable (sh.proc, [] { return juce::String ("machine"); });
            list.addAndMakeVisible (b);
        }
        startTimerHz (10);
    }
    int machine() const { return (int) sh.proc.params.getRawParameterValue ("machine")->load(); }
    const Sector9Processor::ToneSpectrum& spectrum (int m)
    {
        if (! cache.count (m)) cache[m] = Sector9Processor::toneSpectrum (m);       // about 30 ms, once per model
        return cache[m];
    }
    void refresh()
    {
        if (machine() == shown) return;
        shown = machine();
        for (int i = 0; i < modelB.size(); ++i) modelB[i]->setToggleState (i == shown, juce::dontSendNotification);
        repaint();
    }
    void timerCallback() override { if (isShowing()) refresh(); }
    void visibilityChanged() override { if (isVisible()) refresh(); }
    void resized() override
    {
        auto b = getLocalBounds();
        list.setBounds (b.removeFromLeft (240)); b.removeFromLeft (10);
        spec.setBounds (b.removeFromTop (262)); b.removeFromTop (10);
        scope.setBounds (b);
        auto c = list.content();
        for (auto* m : modelB) m->setBounds (c.removeFromTop (40).reduced (0, 3));
    }
    void paint (juce::Graphics&) override {}
    void paintOverChildren (juce::Graphics& g) override
    {
        refresh();
        const int m = juce::jlimit (0, (int) machines().size() - 1, shown);
        const auto& ms = machines()[(size_t) m];
        const auto& t = spectrum (m);
        // the model's figures
        auto box = spec.getBounds().reduced (14).withTrimmedTop (22);
        lcdBox (g, box.toFloat());
        auto rows = box.reduced (12, 8);
        auto line = [&] (const juce::String& k, const juce::String& v, juce::Colour c = col::cyan)
        {
            auto r = rows.removeFromTop (23);
            lcdText (g, k, r.removeFromLeft (170), col::dim, 19.0f);
            lcdText (g, v, r, c, 19.0f);
        };
        lcdText (g, juce::String (ms.name).toUpperCase(), rows.removeFromTop (28), col::titleText, 24.0f);
        line ("BITS", ms.bits > 0 ? juce::String (ms.bits) + " LINEAR, NO DITHER" : juce::String ("32-BIT FLOAT (NO REDUCTION)"));
        line ("STORED AT", ms.rate > 0 ? juce::String (ms.rate / 1000.0, 2) + " KHZ  (NYQUIST " + juce::String (ms.rate / 2000.0, 2) + " KHZ)"
                                       : juce::String ("THE FILE'S OWN RATE"));
        line ("PLAYBACK", ms.interp == Interp::hold ? juce::String ("SAMPLE AND HOLD (NO INTERPOLATION)")
                          : ms.interp == Interp::linear ? juce::String ("LINEAR INTERPOLATION") : juce::String ("CUBIC (4-POINT) INTERPOLATION"));
        line ("OUTPUT FILTER", ms.outCutoffHz > 0 ? "LOW-PASS " + juce::String (ms.outCutoffHz / 1000.0, 1) + " KHZ" : juce::String ("OPEN"));
        line ("VOICES", juce::String (ms.voices));
        line ("CONFIRMED", juce::String (ms.status).toUpperCase(), col::amber);
        line ("MEASURED", "EVERYTHING BUT THE TONE " + juce::String (t.otherDb, 1) + " DB", t.otherDb > -40.0f ? col::orange : col::cyan);

        // spectrum, log frequency 20 Hz - 24 kHz, 0 to -140 dB
        auto a = scope.getBounds().reduced (14).withTrimmedTop (22).withTrimmedBottom (34).withTrimmedLeft (30);
        lcdBox (g, a.toFloat().expanded (4.0f));
        const double lo = std::log (20.0), hi = std::log (24000.0);
        auto xOf = [&] (double hz) { return (float) a.getX() + (float) a.getWidth() * (float) ((std::log (juce::jmax (20.0, hz)) - lo) / (hi - lo)); };
        auto yOf = [&] (float db) { return (float) a.getY() + (float) a.getHeight() * juce::jlimit (0.0f, 1.0f, -db / 140.0f); };
        g.setFont (Fonts::text (10.0f));
        for (double hz : { 20.0, 100.0, 1000.0, 5000.0, 10000.0, 20000.0 })
        {
            g.setColour (col::lcdLine);
            g.drawVerticalLine (juce::roundToInt (xOf (hz)), (float) a.getY(), (float) a.getBottom());
            g.setColour (col::ink);
            g.drawText (hz >= 1000.0 ? juce::String ((int) (hz / 1000)) + "K" : juce::String ((int) hz), juce::roundToInt (xOf (hz)) - 20, a.getBottom() + 6, 40, 12,
                        juce::Justification::centred);
        }
        for (float db : { 0.0f, -40.0f, -80.0f, -120.0f })
        {
            g.setColour (col::lcdLine);
            g.drawHorizontalLine (juce::roundToInt (yOf (db)), (float) a.getX(), (float) a.getRight());
            g.setColour (col::ink);
            g.drawText (juce::String ((int) db), a.getX() - 34, juce::roundToInt (yOf (db)) - 6, 28, 12, juce::Justification::centredRight);
        }
        if (ms.rate > 0)
        {
            const float x = xOf (ms.rate / 2.0);
            g.setColour (col::amber.withAlpha (0.7f));
            g.drawVerticalLine (juce::roundToInt (x), (float) a.getY(), (float) a.getBottom());
            lcdText (g, "STORED NYQUIST", { juce::roundToInt (x) - 120, a.getY() + 4, 114, 16 }, col::amber, 15.0f, juce::Justification::centredRight);
        }
        // one point per pixel column: the loudest bin under it
        const int tb = juce::roundToInt (t.toneHz / t.binHz);
        juce::Path tone, rest;
        for (int px = 0; px < a.getWidth(); ++px)
        {
            const double f0 = std::exp (lo + (hi - lo) * px / a.getWidth()), f1 = std::exp (lo + (hi - lo) * (px + 1) / a.getWidth());
            int k0 = (int) (f0 / t.binHz), k1 = juce::jmax (k0, (int) (f1 / t.binHz));
            k0 = juce::jlimit (1, (int) t.db.size() - 1, k0); k1 = juce::jlimit (1, (int) t.db.size() - 1, k1);
            float db = -140.0f;
            bool isTone = false;
            for (int k = k0; k <= k1; ++k) { db = juce::jmax (db, t.db[(size_t) k]); isTone |= std::abs (k - tb) <= 6; }
            const float x = (float) (a.getX() + px), y = yOf (db);
            auto& p = isTone ? tone : rest;
            p.addRectangle (x, y, 1.0f, (float) a.getBottom() - y);
        }
        g.setColour (col::orange.withAlpha (0.85f)); g.fillPath (rest);
        g.setColour (col::green); g.fillPath (tone);
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.0f));
        g.drawText ("GREEN = THE TONE (1498 HZ). ORANGE = EVERYTHING ELSE: ALIASING, IMAGES, QUANTISATION. MEASURED THROUGH THE ENGINE AT 48 KHZ.",
                    scope.getBounds().reduced (14).removeFromBottom (14), juce::Justification::left);
        if (const auto tag = learnTag (sh.proc, "machine"); tag.isNotEmpty())
        { g.setColour (col::amber); g.setFont (Fonts::label (10.0f)); g.drawText ("MODEL - " + tag, list.getBounds().reduced (12).removeFromBottom (14), juce::Justification::left); }
    }
};

// STRETCH: a pad's sample to a new tempo, printed back to the pad (design/Stretch.dc.html). Offline:
// TIME-STRETCH keeps the pitch (WSOLA, split at the hits), REPITCH plays it slower or faster like tape.
struct StretchPage : juce::Component, private juce::Timer
{
    Shared& sh;
    Panel source { "SOURCE" }, target { "TARGET TEMPO" }, result { "RESULT" };
    Waveform wave;
    juce::OwnedArray<juce::TextButton> barsB, presetB;
    juce::TextButton minusB { "-1" }, plusB { "+1" }, minusFineB { "-0.1" }, plusFineB { "+0.1" }, hostB { "FOLLOW HOST TEMPO" },
                     keepB { "TIME-STRETCH (KEEP PITCH)" }, tapeB { "REPITCH (TAPE)" }, splitB { "SPLIT TRANSIENT / TONAL" },
                     goB { "STRETCH -> PAD" }, undoB { "UNDO" };
    static constexpr int barChoices[] = { 1, 2, 4, 8 };
    int bars = 2, shownPad = -1, hits = 0;
    double targetBpm = 120.0;
    juce::String shownSource;

    explicit StretchPage (Shared& s) : sh (s)
    {
        for (auto* c : { &source, &target, &result }) addAndMakeVisible (c);
        source.addAndMakeVisible (wave);
        for (int b : barChoices)
        {
            auto* x = barsB.add (new juce::TextButton (juce::String (b) + (b == 1 ? " BAR" : " BARS")));
            x->onClick = [this, b] { bars = b; update(); };
            source.addAndMakeVisible (x);
        }
        for (double bpm : { 85.0, 90.0, 100.0, 120.0, 140.0, 174.0 })
        {
            auto* x = presetB.add (new juce::TextButton (juce::String ((int) bpm)));
            x->onClick = [this, bpm] { hostB.setToggleState (false, juce::dontSendNotification); targetBpm = bpm; update(); };
            target.addAndMakeVisible (x);
        }
        auto nudge = [this] (double d) { hostB.setToggleState (false, juce::dontSendNotification); targetBpm = juce::jlimit (20.0, 400.0, std::round ((targetBpm + d) * 10.0) / 10.0); update(); };
        minusB.onClick = [nudge] { nudge (-1.0); };      plusB.onClick = [nudge] { nudge (1.0); };
        minusFineB.onClick = [nudge] { nudge (-0.1); };  plusFineB.onClick = [nudge] { nudge (0.1); };
        hostB.setClickingTogglesState (true);
        hostB.onClick = [this] { update(); };
        for (auto* b : { &keepB, &tapeB }) b->setRadioGroupId (77);
        keepB.setToggleState (true, juce::dontSendNotification);
        for (auto* b : { &keepB, &tapeB, &splitB }) { b->setClickingTogglesState (true); b->onClick = [this] { update(); }; }
        splitB.setToggleState (true, juce::dontSendNotification);
        for (auto* b : { &minusB, &plusB, &minusFineB, &plusFineB, &hostB }) target.addAndMakeVisible (b);
        for (auto* b : { &keepB, &tapeB, &splitB, &goB, &undoB }) result.addAndMakeVisible (b);
        goB.onClick = [this] { run(); };
        undoB.onClick = [this] { const auto what = sh.proc.undoName(); sh.say (sh.proc.undo() ? "undone: " + what : juce::String ("nothing to undo")); shownSource = {}; update(); };
        startTimerHz (4);
    }
    const Sector9Processor::Source& src() const { return sh.proc.padSource (sh.pad); }
    double seconds() const { return src().empty() ? 0.0 : src().audio.getNumSamples() / src().rate; }
    double sourceBpm() const { return seconds() > 0.0 ? bars * 4 * 60.0 / seconds() : 0.0; }
    double ratio() const { return sourceBpm() > 0.0 && targetBpm > 0.0 ? sourceBpm() / targetBpm : 1.0; }
    void timerCallback() override { if (isShowing()) update(); }
    void visibilityChanged() override { if (isVisible()) update(); }
    void update()
    {
        const auto key = src().empty() ? juce::String() : src().name + juce::String (src().audio.getNumSamples());
        if (sh.pad != shownPad || key != shownSource)
        {
            shownPad = sh.pad; shownSource = key;
            hits = src().empty() ? 0 : (int) chop::transients (src().audio, src().rate, 0.5f, 256).size();
            if (seconds() > 0.0)                            // the bar count that gives a tempo nearest 110
            {
                double best = 1e9;
                for (int b : barChoices) { const double bpm = b * 240.0 / seconds(); if (std::abs (bpm - 110.0) < best) { best = std::abs (bpm - 110.0); bars = b; } }
            }
            wave.set (src().empty() ? nullptr : &src().audio, src().loopStart, src().loopEnd);
            wave.caption = src().empty() ? "" : src().name.toUpperCase();
        }
        if (hostB.getToggleState() && sh.proc.hostBpm.load() > 0.0) targetBpm = sh.proc.hostBpm.load();
        for (int i = 0; i < barsB.size(); ++i) barsB[i]->setToggleState (barChoices[i] == bars, juce::dontSendNotification);
        goB.setButtonText ("STRETCH -> PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2));
        if (const auto line = sourceLine(); line != source.aside) { source.aside = line; source.repaint(); }
        goB.setEnabled (! src().empty());
        undoB.setEnabled (sh.proc.undoName().isNotEmpty());
        repaint();
    }
    void run()
    {
        if (src().empty()) return;
        const bool tape = tapeB.getToggleState();
        const auto tag = juce::String (targetBpm, targetBpm == std::round (targetBpm) ? 0 : 1) + (tape ? "R" : "S");
        const auto r = sh.proc.stretchPad (sh.pad, ratio(), tape, splitB.getToggleState(), tag,
                                           Prefs::get().printFolder (Sector9Processor::defaultPrintFolder()));
        sh.say (r.ok ? "pad " + juce::String (sh.pad + 1) + " stretched to " + juce::String (targetBpm, 1) + " bpm: " + r.file.getFileName()
                     : "stretch failed: " + r.error);
        shownSource = {};
        update();
    }
    void resized() override
    {
        auto b = getLocalBounds();
        auto top = b.removeFromTop (b.getHeight() / 2);
        source.setBounds (top); b.removeFromTop (10);
        target.setBounds (b.removeFromLeft (b.getWidth() / 2 - 5)); b.removeFromLeft (10);
        result.setBounds (b);
        auto c = source.content();
        auto row = c.removeFromBottom (30);
        for (auto* x : barsB) { x->setBounds (row.removeFromLeft (90)); row.removeFromLeft (6); }
        c.removeFromBottom (8);
        wave.setBounds (c);
        auto t = target.content().withTrimmedTop (70);
        auto r1 = t.removeFromTop (32);
        for (auto* x : { &minusB, &minusFineB }) { x->setBounds (r1.removeFromLeft (60)); r1.removeFromLeft (6); }
        for (auto* x : { &plusB, &plusFineB }) { x->setBounds (r1.removeFromRight (60)); r1.removeFromRight (6); }
        t.removeFromTop (8);
        auto r2 = t.removeFromTop (32);
        const int pw = (r2.getWidth() - 5 * 6) / 6;
        for (auto* x : presetB) { x->setBounds (r2.removeFromLeft (pw)); r2.removeFromLeft (6); }
        t.removeFromTop (8);
        hostB.setBounds (t.removeFromTop (32));
        auto r = result.content();
        auto modes = r.removeFromTop (32);
        keepB.setBounds (modes.removeFromLeft (modes.getWidth() / 2 - 3)); modes.removeFromLeft (6); tapeB.setBounds (modes);
        r.removeFromTop (6);
        splitB.setBounds (r.removeFromTop (30));
        auto go = r.removeFromBottom (34);
        undoB.setBounds (go.removeFromRight (90)); go.removeFromRight (6); goB.setBounds (go);
    }
    void paintOverChildren (juce::Graphics& g) override
    {
        // target tempo LCD
        auto lcd = target.getBounds().reduced (10).withTrimmedTop (22).removeFromTop (44);
        lcdBox (g, lcd.toFloat());
        lcdText (g, juce::String (targetBpm, 1) + " BPM", lcd.reduced (10, 0), col::cyan, 34.0f, juce::Justification::centred);
        if (hostB.getToggleState())
            lcdText (g, sh.proc.hostBpm.load() > 0.0 ? "HOST" : "NO HOST TEMPO", lcd.reduced (10, 0), col::amber, 17.0f, juce::Justification::centredRight);
        paintResult (g);
    }
    juce::String sourceLine() const
    {
        return src().empty() ? juce::String ("PAD " + juce::String (sh.pad + 1) + " IS EMPTY")
                                     : "PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2) + " - " + juce::String (seconds(), 2) + " S - "
                                       + juce::String (sourceBpm(), 1) + " BPM AS " + juce::String (bars) + " BAR" + (bars > 1 ? "S" : "") + " OF 4/4 - "
                                       + juce::String (hits) + " HITS";
    }
    void paintResult (juce::Graphics& g)
    {
        auto rr = result.getBounds().reduced (10).withTrimmedTop (22 + 32 + 6 + 30 + 8).withTrimmedBottom (44);
        lcdBox (g, rr.toFloat());
        auto lines = rr.reduced (10, 6);
        const double r = ratio(), rc = juce::jlimit (stretch::minRatio, stretch::maxRatio, r);
        const bool tape = tapeB.getToggleState();
        auto line = [&] (const juce::String& s, juce::Colour c) { lcdText (g, s, lines.removeFromTop (22), c, 19.0f); };
        if (src().empty()) { line ("SELECT A PAD WITH A SAMPLE", col::dim); return; }
        line ("RATIO " + juce::String (rc * 100.0, 1) + " %   " + juce::String (seconds(), 2) + " S -> " + juce::String (seconds() * rc, 2) + " S", col::cyan);
        line (tape ? "PITCH " + juce::String (-12.0 * std::log2 (rc), 2) + " ST (TAPE)" : juce::String ("PITCH KEPT"), tape ? col::amber : col::cyan);
        if (r != rc) line ("LIMITED TO 25-400 %", col::orange);
        line ("HARDWARE: S1000 OS 2.0 25-2000 %, S950 1-999 %, S-760 25-400 %", col::dim);
        line (! tape && splitB.getToggleState() ? "HITS KEEP THEIR ATTACK AND LAND ON THE NEW GRID" : ! tape ? "NO SPLIT: HITS MAY SMEAR OR COME EARLY" : "", col::dim);
    }
};

// MOD: per-pad modulation (design/ModMatrix.dc.html): six slots of source -> destination x amount, an LFO
// and a 16-step sequencer. The envelope source is the pad's own ENV (ENGINE page).
struct ModPage : juce::Component, private juce::Timer
{
    using P = Sector9Processor;
    Shared& sh;
    Panel padsP { "PAD" }, matrix { "MATRIX - SOURCE -> DESTINATION x AMOUNT" }, lfoP { "LFO" }, stepP { "STEP SEQUENCER - 1/16 NOTES" },
          macroP { "MACROS - HOST AUTOMATION, RIGHT-CLICK TO LEARN A CC" };
    juce::OwnedArray<juce::TextButton> padB, shapeB, syncB, stepB;
    juce::OwnedArray<Knob> macros;
    juce::TextButton perHitB { "PER HIT" }, freeB { "FREE RUNNING" }, barB { "ON BAR" };
    juce::OwnedArray<juce::ComboBox> srcBox, dstBox;
    juce::OwnedArray<juce::Slider> amount;
    juce::Slider rate { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::TextButton clearB { "CLEAR" }, allB { "ALL" }, invertB { "INVERT" };
    int shownPad = -1;
    static constexpr const char* sources[] = { "OFF", "LFO", "STEP SEQ", "VELOCITY", "MOD WHEEL", "RANDOM", "ENVELOPE",
                                               "MACRO 1", "MACRO 2", "MACRO 3", "MACRO 4" };
    static constexpr const char* dests[] = { "PITCH +/-12 ST", "CUTOFF +/-4 OCT", "PAN", "LEVEL +/-24 DB", "SAMPLE START" };
    static constexpr const char* shapes[] = { "SINE", "TRI", "SAW", "SQR", "S+H" };
    static constexpr const char* syncs[] = { "HZ", "1/2", "1/4", "1/8", "1/16" };

    explicit ModPage (Shared& s) : sh (s)
    {
        for (auto* c : { &padsP, &matrix, &lfoP, &stepP, &macroP }) addAndMakeVisible (c);
        for (int k = 1; k <= P::numMacros; ++k)
        {
            auto* kb = macros.add (new Knob (sh.proc.params, "macro" + juce::String (k), "MACRO " + juce::String (k), col::cyan,
                                             [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + " %"; }));
            macroP.addAndMakeVisible (kb);
        }
        perHitB.setTooltip ("Each hit starts its own LFO from the start of its cycle");
        freeB.setTooltip ("One LFO for the pad that keeps running; when synced it follows the host's beat");
        perHitB.onClick = [this] { mod().lfoFree = 0; refresh (true); };
        freeB.onClick = [this] { mod().lfoFree = 1; refresh (true); };
        barB.setTooltip ("Step 1 on the host's bar line (own clock when the host isn't playing); off: each hit starts at step 1");
        barB.onClick = [this] { mod().stepBar = mod().stepBar.load() != 0 ? 0 : 1; refresh (true); };
        for (int p = 0; p < P::numPads; ++p)
        {
            auto* b = padB.add (new juce::TextButton (juce::String (p + 1).paddedLeft ('0', 2)));
            b->onClick = [this, p] { sh.pad = p; sh.notify(); refresh(); };
            padsP.addAndMakeVisible (b);
        }
        for (int k = 0; k < P::modSlots; ++k)
        {
            auto* sb = srcBox.add (new juce::ComboBox());
            auto* db = dstBox.add (new juce::ComboBox());
            for (int i = 0; i < P::numModSources; ++i) sb->addItem (sources[i], i + 1);
            for (int i = 0; i < P::numModDests; ++i) db->addItem (dests[i], i + 1);
            sb->onChange = [this, k, sb] { slot (k).src = sb->getSelectedId() - 1; repaint(); };
            db->onChange = [this, k, db] { slot (k).dst = db->getSelectedId() - 1; repaint(); };
            auto* a = amount.add (new juce::Slider (juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight));
            a->setRange (-100.0, 100.0, 1.0);
            a->setTextValueSuffix (" %");
            a->setDoubleClickReturnValue (true, 0.0);
            a->onValueChange = [this, k, a] { slot (k).amount = (float) (a->getValue() / 100.0); };
            for (auto* c : { (juce::Component*) sb, (juce::Component*) db, (juce::Component*) a }) matrix.addAndMakeVisible (c);
        }
        for (int i = 0; i < 5; ++i)
        {
            auto* b = shapeB.add (new juce::TextButton (shapes[i]));
            b->onClick = [this, i] { mod().lfoShape = i; refresh (true); };
            auto* y = syncB.add (new juce::TextButton (syncs[i]));
            y->onClick = [this, i] { mod().lfoSync = i; refresh (true); };
            lfoP.addAndMakeVisible (b); lfoP.addAndMakeVisible (y);
        }
        rate.setRange (0.05, 20.0, 0.01);
        rate.setSkewFactorFromMidPoint (2.0);
        rate.setTextValueSuffix (" HZ");
        rate.onValueChange = [this] { mod().lfoHz = (float) rate.getValue(); repaint(); };
        lfoP.addAndMakeVisible (rate);
        lfoP.addAndMakeVisible (perHitB);
        lfoP.addAndMakeVisible (freeB);
        for (int k = 0; k < 16; ++k)
        {
            auto* b = stepB.add (new juce::TextButton (juce::String (k + 1)));
            b->setClickingTogglesState (true);
            b->onClick = [this, k, b] { auto m = mod().steps.load(); m = b->getToggleState() ? m | (1 << k) : m & ~(1 << k); mod().steps = m; repaint(); };
            stepP.addAndMakeVisible (b);
        }
        clearB.onClick = [this] { mod().steps = 0; refresh (true); };
        allB.onClick = [this] { mod().steps = 0xFFFF; refresh (true); };
        invertB.onClick = [this] { mod().steps = ~mod().steps.load() & 0xFFFF; refresh (true); };
        for (auto* b : { &clearB, &allB, &invertB, &barB }) stepP.addAndMakeVisible (b);
        startTimerHz (8);
    }
    P::PadMod& mod() { return sh.proc.padMod (sh.pad); }
    P::ModSlot& slot (int k) { return mod().slots[(size_t) k]; }
    void timerCallback() override { if (isShowing() && sh.pad != shownPad) refresh(); }
    void visibilityChanged() override { if (isVisible()) refresh (true); }
    void refresh (bool force = false)
    {
        if (! force && sh.pad == shownPad) return;
        shownPad = sh.pad;
        auto& m = mod();
        for (int p = 0; p < padB.size(); ++p) padB[p]->setToggleState (p == sh.pad, juce::dontSendNotification);
        for (int k = 0; k < P::modSlots; ++k)
        {
            srcBox[k]->setSelectedId (slot (k).src.load() + 1, juce::dontSendNotification);
            dstBox[k]->setSelectedId (slot (k).dst.load() + 1, juce::dontSendNotification);
            amount[k]->setValue (std::round (slot (k).amount.load() * 100.0f), juce::dontSendNotification);
        }
        for (int i = 0; i < 5; ++i)
        {
            shapeB[i]->setToggleState (i == m.lfoShape.load(), juce::dontSendNotification);
            syncB[i]->setToggleState (i == m.lfoSync.load(), juce::dontSendNotification);
        }
        rate.setValue (m.lfoHz.load(), juce::dontSendNotification);
        rate.setEnabled (m.lfoSync.load() == 0);
        perHitB.setToggleState (m.lfoFree.load() == 0, juce::dontSendNotification);
        freeB.setToggleState (m.lfoFree.load() != 0, juce::dontSendNotification);
        barB.setToggleState (m.stepBar.load() != 0, juce::dontSendNotification);
        for (int k = 0; k < 16; ++k) stepB[k]->setToggleState (((m.steps.load() >> k) & 1) != 0, juce::dontSendNotification);
        repaint();
    }
    void resized() override
    {
        auto b = getLocalBounds();
        padsP.setBounds (b.removeFromTop (64)); b.removeFromTop (10);
        auto bottom = b.removeFromBottom (150); b.removeFromTop (0);
        auto right = b.removeFromRight (420); b.removeFromRight (10);
        macroP.setBounds (right.removeFromBottom (150)); right.removeFromBottom (10);
        lfoP.setBounds (right);
        matrix.setBounds (b);
        auto mc = macroP.content();
        const int mw = mc.getWidth() / P::numMacros;
        for (auto* kb : macros) kb->setBounds (mc.removeFromLeft (mw).reduced (4, 0));
        stepP.setBounds (bottom.withTrimmedTop (10));
        auto pr = padsP.content();
        const int pw = (pr.getWidth() - 15 * 4) / 16;
        for (auto* x : padB) { x->setBounds (pr.removeFromLeft (pw)); pr.removeFromLeft (4); }
        auto m = matrix.content().withTrimmedTop (22);
        for (int k = 0; k < P::modSlots; ++k)
        {
            auto row = m.removeFromTop (42).reduced (0, 5);
            row.removeFromLeft (34);
            srcBox[k]->setBounds (row.removeFromLeft (150)); row.removeFromLeft (8);
            dstBox[k]->setBounds (row.removeFromLeft (170)); row.removeFromLeft (8);
            amount[k]->setBounds (row);
        }
        auto l = lfoP.content();
        auto sh1 = l.removeFromTop (30);
        const int sw = (sh1.getWidth() - 4 * 4) / 5;
        for (auto* x : shapeB) { x->setBounds (sh1.removeFromLeft (sw)); sh1.removeFromLeft (4); }
        l.removeFromTop (6);
        auto sy = l.removeFromTop (30);
        for (auto* x : syncB) { x->setBounds (sy.removeFromLeft (sw)); sy.removeFromLeft (4); }
        l.removeFromTop (6);
        rate.setBounds (l.removeFromTop (28));
        l.removeFromTop (6);
        auto fr = l.removeFromTop (28);
        perHitB.setBounds (fr.removeFromLeft (fr.getWidth() / 2 - 2)); fr.removeFromLeft (4); freeB.setBounds (fr);
        auto st = stepP.content();
        auto tools = st.removeFromRight (180);
        auto col1 = tools.removeFromLeft (88), col2 = tools.withTrimmedLeft (4);
        const int th = juce::jmin (32, col1.getHeight() / 2);
        for (auto* x : { &clearB, &allB }) x->setBounds (col1.removeFromTop (th).reduced (0, 2));
        for (auto* x : { &invertB, &barB }) x->setBounds (col2.removeFromTop (th).reduced (0, 2));
        st.removeFromRight (10);
        const int cw = (st.getWidth() - 15 * 4) / 16;
        for (auto* x : stepB) { x->setBounds (st.removeFromLeft (cw).withSizeKeepingCentre (cw, juce::jmin (st.getHeight(), 70))); st.removeFromLeft (4); }
    }
    void paintOverChildren (juce::Graphics& g) override
    {
        auto m = matrix.getBounds().reduced (8).withTrimmedTop (20);
        auto head = m.removeFromTop (22);
        g.setColour (col::ink);
        g.setFont (Fonts::label (10.0f));
        head.removeFromLeft (34);
        g.drawText ("SOURCE", head.removeFromLeft (158), juce::Justification::left);
        g.drawText ("DESTINATION", head.removeFromLeft (178), juce::Justification::left);
        g.drawText ("AMOUNT", head, juce::Justification::left);
        for (int k = 0; k < P::modSlots; ++k)
        {
            auto row = m.removeFromTop (42);
            g.setColour (slot (k).src.load() != P::srcOff ? col::orange : col::inkSoft);
            g.drawText (juce::String (k + 1).paddedLeft ('0', 2), row.removeFromLeft (30), juce::Justification::centred);
        }
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.0f));
        g.drawFittedText ("EVALUATED EVERY 32 SAMPLES PER VOICE. SAMPLE START IS READ AT THE HIT. A LOADED PROGRAM FOLLOWS THE KEYS PAD'S MATRIX. "
                          "MOD WHEEL IS CC 1. ENVELOPE IS THE PAD'S ENV. MACROS ARE HOST PARAMETERS, SHARED BY ALL PADS.", matrix.getBounds().reduced (12).removeFromBottom (28), juce::Justification::bottomLeft, 2);
        // LFO preview: two cycles of the shape
        auto pv = lfoP.getBounds().reduced (12).withTrimmedTop (20 + 30 + 6 + 30 + 6 + 28 + 6 + 28 + 10).withTrimmedBottom (24);
        lcdBox (g, pv.toFloat());
        auto& md = mod();
        juce::Path path;
        juce::Random r (7);
        float held = r.nextFloat() * 2 - 1;
        for (int x = 0; x <= pv.getWidth() - 12; ++x)
        {
            const double ph = 2.0 * x / (pv.getWidth() - 12);
            if (md.lfoShape.load() == 4 && std::floor (ph) != std::floor (2.0 * (x - 1) / (pv.getWidth() - 12))) held = r.nextFloat() * 2 - 1;
            const float y = P::lfoValue (md.lfoShape.load(), ph - std::floor (ph), held);
            const float px = (float) (pv.getX() + 6 + x), py = (float) pv.getCentreY() - y * (float) (pv.getHeight() / 2 - 8);
            if (x == 0) path.startNewSubPath (px, py); else path.lineTo (px, py);
        }
        g.setColour (col::cyan);
        g.strokePath (path, juce::PathStrokeType (2.0f));
        const int sync = md.lfoSync.load();
        static constexpr double perBeat[] = { 0.0, 0.5, 1.0, 2.0, 4.0 };
        const double bpm = sh.proc.hostBpm.load() > 0.0 ? sh.proc.hostBpm.load() : 120.0;
        g.setColour (col::ink);
        g.setFont (Fonts::label (10.0f));
        const juce::String when = md.lfoFree.load() != 0 ? (sync == 0 ? ", RUNNING" : ", ON THE BEAT") : ", RESTARTED BY EACH HIT";
        g.drawText ((sync == 0 ? juce::String (md.lfoHz.load(), 2) + " HZ"
                               : juce::String (syncs[sync]) + " AT " + juce::String (bpm, 1) + " BPM" + (sh.proc.hostBpm.load() > 0.0 ? "" : " (NO HOST: 120)")
                                   + " = " + juce::String (bpm / 60.0 * perBeat[sync], 2) + " HZ") + when,
                    lfoP.getBounds().reduced (12).removeFromBottom (16), juce::Justification::left);
    }
};

struct PrefsPage : juce::Component, juce::ListBoxModel
{
    Shared& sh;
    Panel crates { "CRATE FOLDERS" }, printing { "PRINTS" }, start { "NEW INSTANCES" }, about { "ABOUT" };
    juce::ListBox list { "crates", this };
    juce::TextButton addB { "+ ADD FOLDER" }, removeB { "REMOVE" }, rescanB { "RESCAN ALL" }, autoB { "MOUNT CRATES ON OPEN" },
                     printFolderB { "CHANGE FOLDER" }, resetB { "RESET ALL PREFS" };
    juce::ComboBox machineBox;
    std::unique_ptr<juce::FileChooser> chooser;

    explicit PrefsPage (Shared& s) : sh (s)
    {
        for (auto* p : { &crates, &printing, &start, &about }) addAndMakeVisible (p);
        for (auto* b : { &addB, &removeB, &rescanB, &autoB }) crates.addAndMakeVisible (b);
        crates.addAndMakeVisible (list);
        crates.screen = [this] { return list.getBounds().expanded (4); };
        list.setRowHeight (20);
        list.setColour (juce::ListBox::backgroundColourId, col::lcd);
        printing.addAndMakeVisible (printFolderB);
        start.addAndMakeVisible (machineBox);
        about.addAndMakeVisible (resetB);
        autoB.setClickingTogglesState (true);
        machineBox.addItem ("PLUGIN DEFAULT (AKAI S950)", 1);
        for (int m = 0; m < (int) machines().size(); ++m) machineBox.addItem (juce::String (machines()[(size_t) m].name).toUpperCase(), m + 2);
        machineBox.onChange = [this] { Prefs::get().setStartMachine (machineBox.getSelectedId() - 2); };
        autoB.onClick = [this] { Prefs::get().setMountCratesOnOpen (autoB.getToggleState()); };
        addB.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Add a crate folder (its disk images mount in the library)");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this] (const juce::FileChooser& fc)
            {
                if (fc.getResult() == juce::File()) return;
                auto a = Prefs::get().crateFolders();
                a.addIfNotAlreadyThere (fc.getResult().getFullPathName());
                Prefs::get().setCrateFolders (a);
                refresh();
                mountCrates (sh);
            });
        };
        removeB.onClick = [this]
        {
            auto a = Prefs::get().crateFolders();
            if (list.getSelectedRow() >= 0) a.remove (list.getSelectedRow());
            Prefs::get().setCrateFolders (a);
            refresh();
        };
        rescanB.onClick = [this] { mountCrates (sh); };
        printFolderB.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Folder for printed WAVs", Prefs::get().printFolder (Sector9Processor::defaultPrintFolder()));
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this] (const juce::FileChooser& fc)
            {
                if (fc.getResult() != juce::File()) { Prefs::get().setPrintFolder (fc.getResult()); repaint(); }
            });
        };
        resetB.onClick = [this] { Prefs::get().reset(); refresh(); };
        refresh();
    }
    static void mountCrates (Shared& sh)          // the folders are listed on the disk thread, not here
    {
        sh.say ("scanning the crate folders...");
        sh.proc.mountFoldersAsync (Prefs::get().crateFolders(), imageExtensions, [&sh, editorAlive = sh.alive] (int mounted, juce::StringArray failed)
        {
            if (! *editorAlive) return;
            sh.say (! failed.isEmpty() ? failed.joinIntoString ("  ")
                    : mounted > 0 ? juce::String (mounted) + " crate image(s) mounted" : juce::String ("no new disk images in the crate folders"));
            sh.notify();
        }, true);
    }
    void refresh()
    {
        list.updateContent();
        autoB.setToggleState (Prefs::get().mountCratesOnOpen(), juce::dontSendNotification);
        machineBox.setSelectedId (Prefs::get().startMachine() + 2, juce::dontSendNotification);
        repaint();
    }
    int getNumRows() override { return Prefs::get().crateFolders().size(); }
    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (selected) { g.setColour (col::lcdLine); g.fillRect (0, 0, w, h); }
        lcdText (g, Prefs::get().crateFolders()[row].toUpperCase(), { 6, 0, w - 12, h }, selected ? col::amber : col::cyan, 18.0f);
    }
    void paintOverChildren (juce::Graphics& g) override
    {
        auto pr = printing.content().removeFromTop (24);
        lcdBox (g, pr.toFloat().translated ((float) printing.getX(), (float) printing.getY()));
        lcdText (g, Prefs::get().printFolder (Sector9Processor::defaultPrintFolder()).getFullPathName().toUpperCase(),
                 pr.translated (printing.getX(), printing.getY()).reduced (6, 0), col::cyan, 17.0f);
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.5f));
        g.drawFittedText ("DISK IMAGES IN THESE FOLDERS (AND ONE LEVEL OF SUBFOLDERS) MOUNT IN THE LIBRARY.",
                          crates.getBounds().reduced (10).removeFromBottom (16), juce::Justification::left, 1);
        g.drawFittedText ("WHICH MACHINE A NEW SECTOR-9 STARTS ON. SAVED SESSIONS KEEP THEIR OWN.",
                          start.getBounds().reduced (10).removeFromBottom (16), juce::Justification::left, 1);
        auto a = about.getBounds().reduced (10).withTrimmedTop (22);
        g.setColour (col::ink);
        g.setFont (Fonts::label (18.0f).withExtraKerningFactor (0.14f));
        g.drawText ("SECTOR-9", a.removeFromTop (24), juce::Justification::left);
        g.setFont (Fonts::text (11.0f));
        g.drawText ("LEGACY DISK SAMPLER - VERSION " + Sector9Editor::buildText().toUpperCase(), a.removeFromTop (18), juce::Justification::left);
        for (auto* l : { "VST3 - CLAP - STANDALONE (AU ON MACOS) - 64-BIT",
                         "READS AKAI S900-S3000, E-MU EIII/E4, ENSONIQ EPS/ASR, KURZWEIL K2000-K2600, ROLAND S-7XX/S-50/550/330/W-30",
                         "MACHINE MODELS ARE BEHAVIOURAL, NOT CIRCUIT MODELS. NAMES BELONG TO THEIR OWNERS.",
                         "FREE SOFTWARE UNDER THE GNU AGPLV3, WITH NO WARRANTY. FONTS: CHAKRA PETCH, VT323 (SIL OFL)",
                         "PREFS APPLY TO EVERY INSTANCE, SAVED TO YOUR USER FOLDER, NOT TO THE PROJECT." })
            g.drawText (l, a.removeFromTop (18), juce::Justification::left);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        auto left = r.removeFromLeft (r.getWidth() / 2 - 4); r.removeFromLeft (8);
        crates.setBounds (left.removeFromTop (left.getHeight() - 120)); left.removeFromTop (8);
        start.setBounds (left);
        printing.setBounds (r.removeFromTop (120)); r.removeFromTop (8);
        about.setBounds (r);
        auto c = crates.content().withTrimmedBottom (22);
        auto b = c.removeFromBottom (30); c.removeFromBottom (8);
        list.setBounds (c.reduced (4));
        for (auto* x : { &addB, &removeB, &rescanB }) { x->setBounds (b.removeFromLeft (110)); b.removeFromLeft (6); }
        autoB.setBounds (b);
        printFolderB.setBounds (printing.content().withTrimmedTop (32).removeFromTop (30).removeFromLeft (140));
        machineBox.setBounds (start.content().removeFromTop (26).removeFromLeft (320));
        resetB.setBounds (about.content().removeFromBottom (30).removeFromLeft (140));
    }
};

// ================================================================ REF SYS page (0.4.0)
// Out 1 played on a reference hi-fi system in a listening room (ReferenceSystem.h): ON, ROOM, STAGE, WALL BASS
// and MIX, and the towers' response as the model computes it (the impulse of a fresh copy, measured by FFT).
struct RefSysPage : juce::Component, private juce::Timer
{
    Shared& sh;
    Panel controls { "REFERENCE SYSTEM - OUT 1" }, curveP { "RESPONSE - TOWERS + WALL BASS (ROOM OFF)" }, notesP { "THE RIG" };
    Learnable<juce::TextButton> onB { "OFF" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onAtt;
    Knob room, stage, wall, mix;
    std::vector<float> responseDb;                 // 20 Hz .. 20 kHz, log-spaced
    float shownWall = -1.0f;
    static constexpr int points = 240;

    explicit RefSysPage (Shared& s)
        : sh (s),
          room  (s.proc.params, "ref_room",  "ROOM",      col::cyan,   [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; }),
          stage (s.proc.params, "ref_stage", "STAGE",     col::cyan,   [] (double v) { return "x" + juce::String (0.85 + 0.5 * v / 100.0, 2); }),
          wall  (s.proc.params, "ref_wall",  "WALL BASS", col::orange, [] (double v) { return "+" + juce::String (5.0 * v / 100.0, 1) + " DB"; }),
          mix   (s.proc.params, "ref_mix",   "MIX",       col::amber,  [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; })
    {
        for (auto* c : { &controls, &curveP, &notesP }) addAndMakeVisible (c);
        for (auto* c : { &curveP, &notesP }) c->setInterceptsMouseClicks (false, false);
        onB.setClickingTogglesState (true);
        onAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (s.proc.params, "ref_on", onB);
        onB.onStateChange = [this] { onB.setButtonText (onB.getToggleState() ? "ON - OUT 1 ON THE REFERENCE SYSTEM" : "OFF - OUT 1 DRY"); };
        onB.onStateChange();
        onB.learnable (s.proc, [] { return juce::String ("ref_on"); });
        controls.addAndMakeVisible (onB);
        for (auto* k : { &room, &stage, &wall, &mix }) controls.addAndMakeVisible (k);
        startTimerHz (10);
    }
    void timerCallback() override { if (isShowing() && wallValue() != shownWall) repaint(); }
    float wallValue() const { return sh.proc.params.getRawParameterValue ("ref_wall")->load(); }
    void measure()                                  // message thread: a 32768-sample impulse at 48 kHz, Mid only
    {                                               // (1.5 Hz bins, so the low end is smooth)
        shownWall = wallValue();
        constexpr int order = 15, n = 1 << order;
        s9::ReferenceSystem rs;
        rs.prepare (48000.0);
        std::vector<float> l ((size_t) n, 0.0f), r ((size_t) n, 0.0f);
        l[0] = r[0] = 1.0f;
        rs.process (l.data(), r.data(), n, { 0.0f, 0.5f, shownWall * 0.01f });
        std::vector<float> fft ((size_t) n * 2, 0.0f);
        for (int i = 0; i < n; ++i) fft[(size_t) i] = 0.5f * (l[(size_t) i] + r[(size_t) i]);
        juce::dsp::FFT (order).performFrequencyOnlyForwardTransform (fft.data());
        responseDb.assign (points, 0.0f);
        for (int i = 0; i < points; ++i)
        {
            const double hz = 20.0 * std::pow (1000.0, (double) i / (points - 1));
            const double at = juce::jlimit (1.0, n / 2 - 2.0, hz * n / 48000.0);      // between two bins
            const int bin = (int) at;
            const float frac = (float) (at - bin);
            responseDb[(size_t) i] = juce::Decibels::gainToDecibels (fft[(size_t) bin] + frac * (fft[(size_t) bin + 1] - fft[(size_t) bin]), -60.0f);
        }
    }
    void resized() override
    {
        auto b = getLocalBounds();
        controls.setBounds (b.removeFromLeft (300)); b.removeFromLeft (10);
        notesP.setBounds (b.removeFromBottom (110)); b.removeFromBottom (10);
        curveP.setBounds (b);
        auto c = controls.content();
        onB.setBounds (c.removeFromTop (34).reduced (0, 3));
        c.removeFromTop (20);
        for (auto pair : { std::pair { &room, &stage }, { &wall, &mix } })
        {
            auto row = c.removeFromTop (112);
            pair.first->setBounds (row.removeFromLeft (row.getWidth() / 2).withSizeKeepingCentre (110, 104));
            pair.second->setBounds (row.withSizeKeepingCentre (110, 104));
            c.removeFromTop (16);
        }
    }
    void paint (juce::Graphics&) override {}
    void paintOverChildren (juce::Graphics& g) override
    {
        if (wallValue() != shownWall || responseDb.empty()) measure();
        // under the knobs: what each one does
        {
            auto c = controls.getBounds().reduced (10).withTrimmedTop (20 + 34 + 20 + 2 * 128 + 4);
            g.setColour (col::inkSoft);
            g.setFont (Fonts::text (11.0f));
            g.drawFittedText ("ROOM: EARLY REFLECTIONS FROM THE SIDE AND BACK WALLS, 7 TO 27 MS.\n"
                              "STAGE: WIDTH WITH A LOCKED CENTRE; THE BASS STAYS NARROW.\n"
                              "WALL BASS: BOUNDARY BASS FROM THE FRONT WALL, 0 TO +5 DB AT 90 HZ.\n"
                              "MIX: THE DRY OUT 1 BACK IN.\n\n"
                              "PADS ON THEIR OWN OUTPUTS STAY DRY. ZERO LATENCY; RIGHT-CLICK A CONTROL FOR MIDI LEARN.",
                              c, juce::Justification::topLeft, 12);
        }
        // response
        auto a = curveP.getBounds().reduced (14).withTrimmedTop (22).withTrimmedBottom (20);
        lcdBox (g, a.toFloat().expanded (4.0f));
        const float top = 8.0f, bottom = -16.0f;
        auto px = [&] (double hz) { return (float) a.getX() + (float) (std::log10 (hz / 20.0) / 3.0) * (float) a.getWidth(); };
        auto py = [&] (float db) { return (float) a.getY() + (top - juce::jlimit (bottom, top, db)) / (top - bottom) * (float) a.getHeight(); };
        g.setColour (col::lcdLine);
        for (double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
            g.drawVerticalLine (juce::roundToInt (px (hz)), (float) a.getY(), (float) a.getBottom());
        for (float db : { 6.0f, 0.0f, -6.0f, -12.0f })
            g.drawHorizontalLine (juce::roundToInt (py (db)), (float) a.getX(), (float) a.getRight());
        g.setFont (Fonts::screen (15.0f));
        g.setColour (col::dim);
        for (auto [hz, t] : { std::pair { 100.0, "100" }, { 1000.0, "1K" }, { 10000.0, "10K" } })
            g.drawText (t, juce::roundToInt (px (hz)) + 3, a.getBottom() - 16, 40, 14, juce::Justification::left);
        for (float db : { 6.0f, 0.0f, -6.0f, -12.0f })
            g.drawText ((db > 0 ? "+" : "") + juce::String ((int) db) + " DB", a.getX() + 4, juce::roundToInt (py (db)) - 15, 60, 14, juce::Justification::left);
        juce::Path curve;
        for (int i = 0; i < (int) responseDb.size(); ++i)
        {
            const double hz = 20.0 * std::pow (1000.0, (double) i / (points - 1));
            if (i == 0) curve.startNewSubPath (px (hz), py (responseDb[(size_t) i]));
            else curve.lineTo (px (hz), py (responseDb[(size_t) i]));
        }
        const bool on = sh.proc.params.getRawParameterValue ("ref_on")->load() > 0.5f;
        g.setColour (on ? col::cyan : col::dim);
        g.strokePath (curve, juce::PathStrokeType (2.0f));
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.0f));
        g.drawText (on ? "THE CURVE OUT 1 PLAYS THROUGH NOW (MID; STAGE AND ROOM NOT SHOWN)."
                       : "OFF: OUT 1 IS DRY. THE CURVE SHOWS WHAT ON WOULD DO.",
                    curveP.getBounds().reduced (14).removeFromBottom (14), juce::Justification::left);
        // the rig
        auto t = notesP.getBounds().reduced (14).withTrimmedTop (22);
        g.setColour (col::ink);
        g.setFont (Fonts::text (11.0f));
        g.drawFittedText ("A HOUSE MODEL OF AN ULTRA-HIGH-END HI-FI RIG IN A LISTENING ROOM, NOT ANY ONE PRODUCT:\n"
                          "TOWERS: DEEP EXTENSION (18 HZ), +0.6 DB OF LOWER-MID WEIGHT AT 180 HZ, A RELAXED PRESENCE (-1 DB AT 2.8 KHZ)"
                          " AND RIBBON AIR (+1.5 DB FROM 11 KHZ).\n"
                          "AMPS AND PREAMP: ULTRA-LINEAR. NO COMPRESSION, NO ADDED DISTORTION; THE DYNAMICS ARE LEFT ALONE.\n"
                          "THE SAME MODEL AS AETHER NAM'S CAB STAGE AND SECTOR 3060'S REF SYS, SO A MIX SOUNDS THE SAME ACROSS THEM.",
                          t, juce::Justification::topLeft, 8);
    }
};

// ================================================================ editor

struct Sector9Editor::Root : juce::Component
{
    Shared& sh;
    juce::TextButton engineTab { "ENGINE" }, chopTab { "CHOP" }, printTab { "PRINT" }, outputsTab { "OUTPUTS" },
                     libraryTab { "LIBRARY" }, prefsTab { "PREFS" }, layersTab { "LAYERS" }, preampTab { "PREAMP" }, dacTab { "DAC" }, stretchTab { "STRETCH" }, modTab { "MOD" },
                     refTab { "REF SYS" };
    EnginePage engine;
    LibraryPage library;
    ChopPage chop;
    PrintPage printPage;
    OutputsPage outputs;
    PrefsPage prefs;
    LayersPage layers;
    PreampPage preamp;
    DacPage dac;
    StretchPage stretchPage;
    ModPage modPage;
    RefSysPage refPage;
    // page numbers: 0 ENGINE, 1 LIBRARY, 2 CHOP, 3 PRINT, 4 OUTPUTS, 5 PREFS, 6 LAYERS, 7 PREAMP, 8 DAC, 9 STRETCH, 10 MOD, 11 REF SYS
    // (tabs in the canvas order)
    std::vector<std::pair<juce::TextButton*, juce::Component*>> pages() 
    {
        return { { &engineTab, &engine }, { &libraryTab, &library }, { &chopTab, &chop }, { &printTab, &printPage }, { &outputsTab, &outputs }, { &prefsTab, &prefs },
                 { &layersTab, &layers }, { &preampTab, &preamp }, { &dacTab, &dac }, { &stretchTab, &stretchPage }, { &modTab, &modPage }, { &refTab, &refPage } };
    }
    juce::String message = "DROP A DISK IMAGE ANYWHERE TO MOUNT IT";
    int lastMidi = 0;
    float midiLed = 0.0f;
    int page = 0;

    explicit Root (Shared& s) : sh (s), engine (s), library (s), chop (s), printPage (s), outputs (s), prefs (s), layers (s), preamp (s), dac (s), stretchPage (s), modPage (s), refPage (s)
    {
        int i = 0;
        for (auto [tab, pageComp] : pages())
        {
            tab->getProperties().set ("tab", true);
            tab->onClick = [this, i] { show (i); };
            addAndMakeVisible (tab);
            addChildComponent (pageComp);
            ++i;
        }
        show (0);
    }
    void show (int p)
    {
        page = p;
        int i = 0;
        for (auto [tab, pageComp] : pages())
        {
            pageComp->setVisible (i == p);
            tab->setToggleState (i == p, juce::dontSendNotification);
            ++i;
        }
        if (p == 2) chop.refresh();
        if (p == 3) printPage.refresh();
        if (p == 5) prefs.refresh();
        repaint();
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (col::bg);
        bevel (g, getLocalBounds().reduced (10).toFloat(), col::chassis, col::chassisLight, col::chassisDark, true, 6.0f);
        auto bar = titleBar();
        g.setColour (col::titleBar);
        g.fillRoundedRectangle (bar.toFloat(), 3.0f);
        g.setColour (juce::Colour (0xff111111));
        g.drawRoundedRectangle (bar.toFloat(), 3.0f, 1.0f);
        g.setColour (col::titleText);
        g.setFont (Fonts::label (22.0f).withExtraKerningFactor (0.14f));
        g.drawText ("SECTOR-9", bar.withTrimmedLeft (12).withWidth (160), juce::Justification::centredLeft);
        g.setColour (col::titleSub);
        g.setFont (Fonts::text (11.0f).withExtraKerningFactor (0.18f));
        static const char* subtitles[] = { "LEGACY DISK SAMPLER", "DISK & PATCH LIBRARY", "CHOP & SLICE", "PRINT THROUGH THE MACHINE", "OUTPUT ROUTING", "PREFERENCES", "PROGRAM LAYERS", "INPUT DRIVE PREAMP", "VINTAGE DAC SETTINGS", "TIME-STRETCH", "MODULATION MATRIX", "REFERENCE SYSTEM" };
        g.drawText (subtitles[page], bar.withTrimmedLeft (170).withWidth (260), juce::Justification::centredLeft);
        auto led = [&] (int x, const char* label, juce::Colour c, bool on)
        {
            const auto dot = juce::Rectangle<float> ((float) x, (float) bar.getCentreY() - 4.0f, 8.0f, 8.0f);
            if (on) { g.setColour (c.withAlpha (0.4f)); g.fillEllipse (dot.expanded (3.0f)); }
            g.setColour (on ? c : c.darker (0.8f));
            g.fillEllipse (dot);
            g.setColour (col::titleSub);
            g.setFont (Fonts::text (11.0f));
            g.drawText (label, x + 13, bar.getY(), 40, bar.getHeight(), juce::Justification::centredLeft);
        };
        led (bar.getRight() - 110, "DISK", col::orange, sh.proc.mounting() ? (juce::Time::getMillisecondCounter() / 150) % 2 == 0   // blink while reading
                                                                          : ! sh.proc.mounted().empty());
        led (bar.getRight() - 56, "MIDI", col::green, midiLed > 0.0f);

        // status bar
        const int m = (int) sh.proc.params.getRawParameterValue ("machine")->load();
        int outs = 0;
        for (int b = 1; b < sh.proc.getBusCount (false); ++b) outs += sh.proc.getBus (false, b)->isEnabled() ? 1 : 0;
        auto st = statusBar();
        lcdText (g, "VOICES " + juce::String (sh.proc.activeVoices()) + "/" + juce::String (machines()[(size_t) m].voices)
                      + "     OUT 1" + (outs > 0 ? " + " + juce::String (outs) + " PAD OUTS" : juce::String (" (ENABLE PAD OUTS IN THE HOST)"))
                      + "     DAC " + juce::String (machines()[(size_t) m].name).toUpperCase() + "     " + statusMessage().toUpperCase(),
                 st, col::titleBar, 17.0f);
        lcdText (g, "SECTOR-9 " + juce::String (SECTOR9_VERSION) + " " + juce::String (SECTOR9_COMMIT).toUpperCase()
                        + (SECTOR9_LOCAL_CHANGES ? "+" : ""), st, col::titleBar, 17.0f, juce::Justification::centredRight);
    }
    juce::Rectangle<int> inner() const { return getLocalBounds().reduced (20); }
    juce::Rectangle<int> titleBar() const { return inner().removeFromTop (38); }
    juce::Rectangle<int> statusBar() const { return inner().removeFromBottom (20); }
    void resized() override
    {
        auto bar = titleBar();
        // canvas order; each tab as wide as its name
        const std::vector<juce::TextButton*> order { &engineTab, &dacTab, &preampTab, &chopTab, &layersTab, &stretchTab, &modTab, &printTab, &libraryTab, &outputsTab, &refTab, &prefsTab };
        auto width = [] (juce::TextButton* t) { return juce::roundToInt (juce::GlyphArrangement::getStringWidth (Fonts::label (10.0f).withExtraKerningFactor (0.1f), t->getButtonText())) + 22; };
        int total = 0;
        for (auto* t : order) total += width (t) + 3;
        auto tabs = bar.withTrimmedRight (130).removeFromRight (total).reduced (0, 7);
        for (auto* t : order) { t->setBounds (tabs.removeFromLeft (width (t))); tabs.removeFromLeft (3); }
        auto body = inner().withTrimmedTop (46).withTrimmedBottom (28);
        for (auto [tab, pageComp] : pages()) pageComp->setBounds (body);
    }
    juce::String statusMessage() const
    {
        if (const auto id = sh.proc.learning(); id.isNotEmpty())
            if (auto* prm = sh.proc.params.getParameter (id))
                return "MIDI LEARN: MOVE A CONTROL FOR " + prm->getName (40) + " (ESC CANCELS)";
        return message;
    }
    void tick()
    {
        const int midi = sh.proc.midiActivity.load();
        if (midi != lastMidi) { lastMidi = midi; midiLed = 1.0f; }
        else midiLed = juce::jmax (0.0f, midiLed - 0.2f);
        engine.tick();
        repaint (titleBar());
        repaint (statusBar());
    }
    void refresh()
    {
        engine.refresh(); library.rebuild();
        if (chop.isVisible()) chop.refresh();
        if (printPage.isVisible()) printPage.update();
        repaint();
    }
    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)) { PadWave::undo (sh); return true; }
        if (k == juce::KeyPress::escapeKey && sh.proc.learning().isNotEmpty()) { sh.proc.learn ({}); return true; }
        return false;
    }
};

juce::File Sector9Editor::Shared::imageFile (const disk::Image* img) const
{
    for (auto& m : proc.mounted()) if (m.image.get() == img) return m.file;
    return {};
}

const disk::Image* Sector9Editor::Shared::imageFor (const juce::String& path) const
{
    for (auto& m : proc.mounted()) if (m.file.getFullPathName() == path) return m.image.get();
    return nullptr;
}

Sector9Editor::Sector9Editor (Sector9Processor& p) : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&theme);
    // Text that doesn't fit wraps onto its lines or ends in "...", never squeezed: JUCE's default compresses a
    // line down to 70 % of its width, which reads as squashed letters (seen in a host). This static lives in
    // the plugin's own copy of JUCE, so other plugins in the host are not affected.
    juce::Font::setDefaultMinimumHorizontalScaleFactor (1.0f);
    root = std::make_unique<Root> (shared);
    shared.changed = [this] { root->refresh(); };
    shared.say = [this] (const juce::String& m) { root->message = m; root->repaint(); };
    shared.showPage = [this] (int p) { showPage (p); };
    proc.onLibraryChanged = [this] { root->refresh(); };
    addAndMakeVisible (*root);
    root->setWantsKeyboardFocus (true);          // Ctrl+Z reaches it when nothing else has focus
    // PREFS: crate folders mount when this instance's window first opens, also when a session has already
    // mounted disks for its pads (they used to be skipped then).
    if (Prefs::get().mountCratesOnOpen() && ! proc.cratesMounted && ! Prefs::get().crateFolders().isEmpty())
    {
        proc.cratesMounted = true;
        PrefsPage::mountCrates (shared);
    }
    if (const int lost = proc.missingCount(); lost > 0)
        shared.say (juce::String (lost) + " pad(s)" + (proc.programMissing().isNotEmpty() ? "/program" : "")
                    + (proc.missingZoneSamples() > 0 ? "/zone sample(s)" : "")
                    + " could not find their files - LOCATE FOLDER on the loop view");
    else if (! proc.missingDisks().isEmpty())
        shared.say (juce::String (proc.missingDisks().size()) + " saved disk(s) not found: "
                    + juce::File (proc.missingDisks()[0]).getFileName() + (proc.missingDisks().size() > 1 ? " ..." : ""));
    root->setBounds (0, 0, designW, designH);
    setResizable (true, true);
    setResizeLimits (800, 800 * designH / designW, 1920, 1920 * designH / designW);
    getConstrainer()->setFixedAspectRatio ((double) designW / designH);
    setSize (1120, 1120 * designH / designW);
    startTimerHz (20);
}

Sector9Editor::~Sector9Editor()
{
    *shared.alive = false;
    proc.onLibraryChanged = nullptr;
    setLookAndFeel (nullptr);
}

void Sector9Editor::paint (juce::Graphics& g) { g.fillAll (col::bg); }

void Sector9Editor::resized()
{
    root->setTransform (juce::AffineTransform::scale ((float) getWidth() / designW));
}

void Sector9Editor::timerCallback() { root->tick(); }

void Sector9Editor::filesDropped (const juce::StringArray& files, int, int)
{
    juce::StringArray images;
    for (auto& f : files) if (! hasExtension (juce::File (f), audioExtensions)) images.add (f);
    if (! images.isEmpty()) { mountFiles (shared, images); root->show (1); }
    else shared.say ("drop WAVs onto a pad; drop disk images anywhere");
}

void Sector9Editor::showPage (int page) { root->show (page); }

juce::String Sector9Editor::buildText()
{
    return juce::String (SECTOR9_VERSION) + " " + SECTOR9_COMMIT + (SECTOR9_LOCAL_CHANGES ? " + local changes" : "");
}

juce::PopupMenu Sector9Editor::layersAddMenu() { return root->layers.addMenuItems(); }
void Sector9Editor::layersAddChosen (int itemId) { root->layers.addChosen (itemId); }
int Sector9Editor::layersSelected() const { return root->layers.sel; }

juce::Rectangle<int> Sector9Editor::layersZoneBox (int zone)
{
    auto& page = root->layers;
    const auto& zs = proc.zoneList();
    if (zone < 0 || zone >= (int) zs.size()) return {};
    return getLocalArea (&page, page.box (zs[(size_t) zone]).toNearestInt());
}
