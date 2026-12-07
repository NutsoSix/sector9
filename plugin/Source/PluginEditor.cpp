#include "PluginEditor.h"
#include <set>

using namespace ui;
using Shared = Sector9Editor::Shared;

namespace
{
const juce::String dragPrefix = "S9SAMPLE|";
const juce::StringArray imageExtensions { ".iso", ".bin", ".img", ".efe", ".ede", ".eda", ".out", ".s50", ".s55", ".s33", ".w30" };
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
    juce::String caption, emptyText = "NO SAMPLE";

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
            lcdText (g, "LOOP", juce::Rectangle<float> (x0 + 6, r.getY() + 4, 80, 18).toNearestInt(), col::amber, 17.0f);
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

// ---------------------------------------------------------------- knob with label and LCD value
struct Knob : juce::Component
{
    juce::Slider slider { juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox };
    juce::String name;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> att;
    std::function<juce::String (double)> format;

    Knob (juce::AudioProcessorValueTreeState& s, const juce::String& id, juce::String label, juce::Colour pointer, std::function<juce::String (double)> f)
        : name (std::move (label)), format (std::move (f))
    {
        slider.setColour (juce::Slider::thumbColourId, pointer);
        slider.setRotaryParameters (juce::degreesToRadians (225.0f), juce::degreesToRadians (495.0f), true);
        addAndMakeVisible (slider);
        bind (s, id);
        slider.onValueChange = [this] { repaint(); };
    }
    void bind (juce::AudioProcessorValueTreeState& s, const juce::String& id)     // per-pad knobs follow the selection
    {
        att.reset();
        att = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (s, id, slider);
        if (auto* p = s.getParameter (id)) slider.setDoubleClickReturnValue (true, p->convertFrom0to1 (p->getDefaultValue()));
        repaint();
    }
    void resized() override { slider.setBounds (getLocalBounds().removeFromTop (62)); }
    void paint (juce::Graphics& g) override
    {
        g.setColour (col::ink);
        g.setFont (Fonts::label (10.0f).withExtraKerningFactor (0.08f));
        g.drawText (name, 0, 64, getWidth(), 14, juce::Justification::centred);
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

void mountFiles (Shared& sh, const juce::StringArray& files)
{
    sh.say ("reading " + juce::String (files.size()) + " image(s)...");
    sh.proc.mountAsync (files, [&sh, editorAlive = sh.alive] (int mounted, juce::StringArray failed)
    {
        if (! *editorAlive) return;
        sh.say (failed.isEmpty() ? juce::String (mounted) + " image(s) mounted" : failed.joinIntoString ("  "));
        sh.notify();
    });
}

void chooseImages (Shared& sh, std::unique_ptr<juce::FileChooser>& chooser)
{
    chooser = std::make_unique<juce::FileChooser> ("Mount sampler disk images", juce::File(),
                                                   "*.iso;*.bin;*.img;*.efe;*.ede;*.eda;*.out;*.s50;*.s55;*.s33;*.w30;*");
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
        aside = ".ISO .BIN .IMG .EFE .OUT";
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
        sh.image = img; sh.sampleId = img->samples[(size_t) si].id;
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

// Selected pad's sample, with its loop.
struct PadWave : Panel
{
    Shared& sh;
    Waveform wave;
    juce::TextButton playB { "AUDITION PAD" }, clearB { "CLEAR PAD" };

    explicit PadWave (Shared& s) : sh (s)
    {
        addAndMakeVisible (wave);
        addAndMakeVisible (playB);
        addAndMakeVisible (clearB);
        wave.emptyText = "EMPTY PAD - DRAG A SAMPLE ONTO A PAD BELOW";
        playB.onClick = [this] { sh.proc.keyboard.noteOn (1, Sector9Processor::firstNote + sh.pad, 0.9f);
                                 juce::Timer::callAfterDelay (1500, [this] { sh.proc.keyboard.noteOff (1, Sector9Processor::firstNote + sh.pad, 0.0f); }); };
        clearB.onClick = [this] { sh.proc.clearPad (sh.pad); sh.notify(); };
        refresh();
    }
    void refresh()
    {
        const auto& src = sh.proc.padSource (sh.pad);
        title = "LOOP VIEW - PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2) + (src.empty() ? "" : " - " + src.name.toUpperCase());
        aside = src.empty() ? "" : khz (src.rate) + (src.audio.getNumChannels() > 1 ? " STEREO" : " MONO");
        wave.set (src.empty() ? nullptr : &src.audio, src.loopStart, src.loopEnd);
        wave.caption = src.empty() ? "" : "ROOT " + noteName (src.root) + "  -  "
                     + (src.loopStart >= 0 ? "LOOP " + juce::String (src.loopStart) + "-" + juce::String (src.loopEnd) : juce::String ("ONE-SHOT"))
                     + "  -  " + juce::String (src.audio.getNumSamples() / src.rate, 2) + " S";
        repaint();
    }
    void resized() override
    {
        auto r = content();
        auto b = r.removeFromBottom (30);
        r.removeFromBottom (6);
        wave.setBounds (r);
        playB.setBounds (b.removeFromLeft (130)); b.removeFromLeft (6);
        clearB.setBounds (b.removeFromLeft (110));
    }
};

// Vintage DAC / machine model picker.
struct DacPanel : Panel
{
    Shared& sh;
    struct Machine : juce::Button
    {
        int index;
        explicit Machine (int i) : juce::Button (machines()[(size_t) i].name), index (i) { setClickingTogglesState (false); }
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
            b->setTooltip (machines()[(size_t) i].status);
            b->onClick = [this, i]
            {
                auto* prm = sh.proc.params.getParameter ("machine");
                prm->setValueNotifyingHost (prm->convertTo0to1 ((float) i));
            };
            addAndMakeVisible (b);
        }
        update();
    }
    void update()
    {
        const int m = (int) sh.proc.params.getRawParameterValue ("machine")->load();
        for (auto* b : buttons) b->setToggleState (b->index == m, juce::dontSendNotification);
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
    juce::TextButton padsB { "PADS" }, keysB { "KEYS" };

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
        update();
    }
    void setMode (int m)
    {
        auto* prm = sh.proc.params.getParameter ("mode");
        prm->setValueNotifyingHost (prm->convertTo0to1 ((float) m));
    }
    void update()
    {
        const bool keys = sh.proc.params.getRawParameterValue ("mode")->load() > 0.5f;
        padsB.setToggleState (! keys, juce::dontSendNotification);
        keysB.setToggleState (keys, juce::dontSendNotification);
    }
    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        g.setColour (col::ink);
        g.setFont (Fonts::label (10.0f).withExtraKerningFactor (0.08f));
        g.drawText ("PLAY MODE", modeArea().removeFromBottom (36).translated (0, 2), juce::Justification::centredTop);
        g.setColour (col::inkSoft);
        g.setFont (Fonts::text (10.0f));
        g.drawFittedText ("PADS: NOTES 36-51, ONE PAD EACH.\nKEYS: THE KEYS PAD ACROSS THE KEYBOARD.", modeArea().removeFromBottom (26), juce::Justification::centredBottom, 2);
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
        g.setColour (src.empty() ? col::inkSoft : col::ink);
        g.drawFittedText (src.empty() ? "--" : src.name.toUpperCase(), in, juce::Justification::centredLeft, 2);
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
    int bound = -1;
    Knob tune, level, pan;
    juce::ComboBox out, choke;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> outAtt, chokeAtt;
    juce::TextButton folderB { "LOAD FOLDER -> 16 PADS" }, clearAllB { "CLEAR ALL PADS" };

    explicit PadInfo (Shared& s)
        : Panel ("PAD INFO"), sh (s),
          tune (s.proc.params, Sector9Processor::padParam (0, "tune"), "TUNE", col::amber,
                [] (double v) { return (v > 0 ? "+" : "") + juce::String (v, std::abs (v - std::round (v)) < 0.005 ? 0 : 2) + " ST"; }),
          level (s.proc.params, Sector9Processor::padParam (0, "level"), "LEVEL", col::cyan,
                 [] (double v) { return v <= -47.95 ? juce::String ("-INF") : juce::String (v, 1) + " DB"; }),
          pan (s.proc.params, Sector9Processor::padParam (0, "pan"), "PAN", col::cyan,
               [] (double v) { const int p = juce::roundToInt (v * 100); return p == 0 ? juce::String ("C") : (p < 0 ? "L" : "R") + juce::String (std::abs (p)); })
    {
        for (auto* k : { &tune, &level, &pan }) addAndMakeVisible (k);
        out.addItem ("OUT AUTO", 1);
        for (int o = 1; o <= Sector9Processor::numPads; ++o) out.addItem ("OUT " + juce::String (o), o + 1);
        choke.addItem ("NO CHOKE", 1);
        for (int c = 1; c <= Sector9Processor::chokeGroups; ++c) choke.addItem ("CHOKE " + juce::String (c), c + 1);
        out.setTooltip ("Output: Auto = the pad's own output when the host enables it, else Out 1");
        choke.setTooltip ("Pads in the same choke group cut each other off, like open and closed hi-hats");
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
        clearAllB.onClick = [this] { for (int p = 0; p < Sector9Processor::numPads; ++p) sh.proc.clearPad (p); sh.notify(); };
        follow();
    }
    void follow()            // attach the controls to the selected pad's parameters
    {
        if (bound == sh.pad) return;
        bound = sh.pad;
        auto& ps = sh.proc.params;
        tune.bind (ps, Sector9Processor::padParam (bound, "tune"));
        level.bind (ps, Sector9Processor::padParam (bound, "level"));
        pan.bind (ps, Sector9Processor::padParam (bound, "pan"));
        outAtt.reset(); chokeAtt.reset();
        outAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (ps, Sector9Processor::padParam (bound, "out"), out);
        chokeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (ps, Sector9Processor::padParam (bound, "choke"), choke);
        repaint();
    }
    juce::Rectangle<int> screenArea() const { return content().removeFromTop (64); }
    void paint (juce::Graphics& g) override
    {
        Panel::paint (g);
        aside = "PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2);
        auto r = screenArea();
        lcdBox (g, r.toFloat());
        r = r.reduced (10, 4);
        const auto& src = sh.proc.padSource (sh.pad);
        auto line = [&] (const juce::String& s, juce::Colour c) { lcdText (g, s, r.removeFromTop (19), c, 18.0f); };
        if (src.empty()) { line ("EMPTY", col::dim); return; }
        static const char* loopNames[] = { "LOOP", "ALT LOOP", "LOOP+REL" };
        line (src.name.toUpperCase(), col::amber);
        line (khz (src.rate) + (src.audio.getNumChannels() > 1 ? " ST" : " MONO") + "  ROOT " + noteName (src.root)
                + (src.loopStart >= 0 ? juce::String ("  ") + loopNames[juce::jlimit (0, 2, src.loopType)] : juce::String ("  ONE-SHOT")), col::cyan);
        line (src.origin.contains ("|") ? "FROM " + juce::File (src.origin.upToFirstOccurrenceOf ("|", false, false)).getFileName().toUpperCase()
                                        : juce::String ("FROM WAV FILE"), col::dim);
    }
    void resized() override
    {
        auto r = content();
        r.removeFromTop (68);
        auto b = r.removeFromBottom (34);
        clearAllB.setBounds (b.removeFromRight (110)); b.removeFromRight (6);
        folderB.setBounds (b);
        r.removeFromBottom (6);
        auto combos = r.removeFromBottom (24);
        out.setBounds (combos.removeFromLeft (combos.getWidth() / 2 - 3)); combos.removeFromLeft (6);
        choke.setBounds (combos);
        const int w = r.getWidth() / 3;
        for (auto* k : { &tune, &level, &pan })
            k->setBounds (r.removeFromLeft (w).withSizeKeepingCentre (juce::jmin (w, 96), 104));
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
    juce::TextButton auditionB { "> AUDITION" }, stopB { "STOP" }, loadB { "LOAD TO PAD" }, folderB { "LOAD FOLDER -> PADS 1-16" };
    std::unique_ptr<juce::FileChooser> chooser;

    struct Row { const disk::Image* img; int sample; };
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
            if (sh.image == crateFilter) { sh.image = nullptr; sh.sampleId = {}; }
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
        for (auto* b : { &auditionB, &stopB, &loadB, &folderB }) preview.addAndMakeVisible (b);
        loadB.getProperties().set ("hot", true);
        auditionB.onClick = [this] { if (auto* s = sh.sample()) sh.proc.audition (*sh.image, *s); };
        stopB.onClick = [this] { sh.proc.stopAudition(); };
        loadB.onClick = [this]
        {
            if (auto* s = sh.sample())
            {
                juce::String error;
                sh.say (sh.proc.loadFromDisk (sh.pad, *sh.image, *s, error) ? s->name + " -> PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2)
                                                                             : "could not load: " + error);
                sh.notify();
            }
        };
        folderB.onClick = [this]
        {
            if (auto* s = sh.sample()) { sh.say (juce::String (sh.proc.loadFolderFromDisk (*sh.image, s->folder, 0)) + " sample(s) -> pads 1-16"); sh.notify(); }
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
        loadB.setButtonText ("LOAD TO PAD " + juce::String (sh.pad + 1).paddedLeft ('0', 2));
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

        auto lcd = previewInfoArea();
        lcdBox (g, lcd.toFloat());
        auto r = lcd.reduced (10, 6);
        auto line = [&] (const juce::String& t, juce::Colour c) { lcdText (g, t, r.removeFromTop (20), c, 19.0f); };
        if (const auto* s = sh.sample())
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
        auditionB.setBounds (top.removeFromLeft (top.getWidth() * 2 / 3 - 3)); top.removeFromLeft (6); stopB.setBounds (top);
        b.removeFromTop (6); loadB.setBounds (b.removeFromTop (34));
        b.removeFromTop (6); folderB.setBounds (b.removeFromTop (34));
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
        if (row < (int) rows.size() && rows[(size_t) row].img == sh.image && rows[(size_t) row].img->samples[(size_t) rows[(size_t) row].sample].id == sh.sampleId)
            g.fillAll (col::amber);
        else if (selected) g.fillAll (col::lcdLine);
    }
    void paintCell (juce::Graphics& g, int row, int column, int w, int h, bool) override
    {
        if (row >= (int) rows.size()) return;
        const auto& [img, si] = rows[(size_t) row];
        const auto& s = img->samples[(size_t) si];
        const bool cur = img == sh.image && s.id == sh.sampleId;
        juce::String t;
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
    void cellClicked (int row, int, const juce::MouseEvent&) override
    {
        if (row >= (int) rows.size()) return;
        sh.image = rows[(size_t) row].img;
        sh.sampleId = sh.image->samples[(size_t) rows[(size_t) row].sample].id;
        sh.notify();
    }
    void cellDoubleClicked (int row, int col, const juce::MouseEvent& e) override
    {
        cellClicked (row, col, e);
        if (auto* s = sh.sample()) sh.proc.audition (*sh.image, *s);
    }
    juce::var getDragSourceDescription (const juce::SparseSet<int>& sel) override
    {
        if (sel.isEmpty() || sel[0] >= (int) rows.size()) return {};
        const auto& r = rows[(size_t) sel[0]];
        return dragFor (sh, *r.img, r.img->samples[(size_t) r.sample]);
    }
};

} // namespace

// ================================================================ editor

struct Sector9Editor::Root : juce::Component
{
    Shared& sh;
    juce::TextButton engineTab { "ENGINE" }, libraryTab { "LIBRARY" };
    EnginePage engine;
    LibraryPage library;
    juce::String message = "DROP A DISK IMAGE ANYWHERE TO MOUNT IT";
    int lastMidi = 0;
    float midiLed = 0.0f;
    int page = 0;

    explicit Root (Shared& s) : sh (s), engine (s), library (s)
    {
        for (auto* t : { &engineTab, &libraryTab }) { t->getProperties().set ("tab", true); addAndMakeVisible (t); }
        engineTab.onClick = [this] { show (0); };
        libraryTab.onClick = [this] { show (1); };
        addAndMakeVisible (engine);
        addChildComponent (library);
        show (0);
    }
    void show (int p)
    {
        page = p;
        engine.setVisible (p == 0);
        library.setVisible (p == 1);
        engineTab.setToggleState (p == 0, juce::dontSendNotification);
        libraryTab.setToggleState (p == 1, juce::dontSendNotification);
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
        g.drawText (page == 0 ? "LEGACY DISK SAMPLER" : "DISK & PATCH LIBRARY", bar.withTrimmedLeft (170).withWidth (260), juce::Justification::centredLeft);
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
                      + "     DAC " + juce::String (machines()[(size_t) m].name).toUpperCase() + "     " + message.toUpperCase(),
                 st, col::titleBar, 17.0f);
        lcdText (g, "(C) 1999-2027 - SECTOR-9 0.2", st, col::titleBar, 17.0f, juce::Justification::centredRight);
    }
    juce::Rectangle<int> inner() const { return getLocalBounds().reduced (20); }
    juce::Rectangle<int> titleBar() const { return inner().removeFromTop (38); }
    juce::Rectangle<int> statusBar() const { return inner().removeFromBottom (20); }
    void resized() override
    {
        auto bar = titleBar();
        auto tabs = bar.withTrimmedRight (130).removeFromRight (150).reduced (0, 7);
        engineTab.setBounds (tabs.removeFromLeft (70)); tabs.removeFromLeft (4);
        libraryTab.setBounds (tabs.removeFromLeft (76));
        auto body = inner().withTrimmedTop (46).withTrimmedBottom (28);
        engine.setBounds (body);
        library.setBounds (body);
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
    void refresh() { engine.refresh(); library.rebuild(); repaint(); }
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
    root = std::make_unique<Root> (shared);
    shared.changed = [this] { root->refresh(); };
    shared.say = [this] (const juce::String& m) { root->message = m; root->repaint(); };
    proc.onLibraryChanged = [this] { root->refresh(); };
    addAndMakeVisible (*root);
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
