#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "BinaryData.h"

// The 1999-style look from design/Main.dc.html and design/Library.dc.html: grey chassis,
// bevelled panels and buttons, green-on-black LCDs. Fonts: Chakra Petch and VT323 (SIL OFL 1.1,
// Resources/fonts).
namespace ui
{
namespace col
{
    const juce::Colour bg { 0xff1b1d20 }, chassis { 0xffc4c7cb }, chassisLight { 0xffeef0f2 }, chassisDark { 0xff6d7176 },
        panel { 0xffb5b8bc }, panelDark { 0xff7c8086 }, panelLight { 0xffe9ebed },
        titleBar { 0xff2a2e33 }, titleText { 0xffe8eaed }, titleSub { 0xffa9b0b8 }, tabBorder { 0xff4b525a }, tabText { 0xffcfd4da },
        lcd { 0xff0d221d }, lcdBorder { 0xff2b2f33 }, lcdLine { 0xff1f4a3e }, cyan { 0xff7cf0c4 }, amber { 0xffffb25a }, dim { 0xff5fa88f },
        button { 0xffd7d9dc }, buttonLight { 0xfff5f6f7 }, orange { 0xffff7a1a }, orangeLight { 0xffffc08a }, orangeDark { 0xff8a3f08 },
        ink { 0xff1d2024 }, inkSoft { 0xff4a4f55 }, green { 0xff43e08f }, knob { 0xff2f3338 }, knobRim { 0xffdfe2e5 };
}

struct Fonts
{
    juce::Typeface::Ptr bold = juce::Typeface::createSystemTypefaceFor (BinaryData::ChakraPetchBold_ttf, BinaryData::ChakraPetchBold_ttfSize);
    juce::Typeface::Ptr semi = juce::Typeface::createSystemTypefaceFor (BinaryData::ChakraPetchSemiBold_ttf, BinaryData::ChakraPetchSemiBold_ttfSize);
    juce::Typeface::Ptr lcd  = juce::Typeface::createSystemTypefaceFor (BinaryData::VT323Regular_ttf, BinaryData::VT323Regular_ttfSize);

    static Fonts& get() { static Fonts f; return f; }
    static juce::Font label (float h)  { return juce::Font (juce::FontOptions (get().bold).withHeight (h)); }
    static juce::Font text (float h)   { return juce::Font (juce::FontOptions (get().semi).withHeight (h)); }
    static juce::Font screen (float h) { return juce::Font (juce::FontOptions (get().lcd).withHeight (h)); }
};

// Raised (out) or sunken (in) bevel, as the design's light-top-left / dark-bottom-right borders.
inline void bevel (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour fill, juce::Colour light, juce::Colour dark, bool raised = true, float radius = 2.0f)
{
    g.setColour (fill);
    g.fillRoundedRectangle (r, radius);
    auto a = raised ? light : dark, b = raised ? dark : light;
    g.setColour (a);
    g.drawLine (r.getX() + radius, r.getY() + 0.5f, r.getRight() - radius, r.getY() + 0.5f);
    g.drawLine (r.getX() + 0.5f, r.getY() + radius, r.getX() + 0.5f, r.getBottom() - radius);
    g.setColour (b);
    g.drawLine (r.getX() + radius, r.getBottom() - 0.5f, r.getRight() - radius, r.getBottom() - 0.5f);
    g.drawLine (r.getRight() - 0.5f, r.getY() + radius, r.getRight() - 0.5f, r.getBottom() - radius);
}

inline void lcdBox (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setColour (col::lcd);
    g.fillRoundedRectangle (r, 2.0f);
    g.setColour (col::lcdBorder);
    g.drawRoundedRectangle (r.reduced (1.0f), 2.0f, 2.0f);
}

// A bevelled panel with a bold spaced title, as each box on the design pages.
struct Panel : juce::Component
{
    juce::String title, aside;
    std::function<juce::Rectangle<int>()> screen;      // optional LCD area painted under the children
    explicit Panel (juce::String t = {}) : title (std::move (t)) {}
    void paint (juce::Graphics& g) override
    {
        bevel (g, getLocalBounds().toFloat(), col::panel, col::panelLight, col::panelDark, false, 3.0f);
        if (screen) lcdBox (g, screen().toFloat());
        if (title.isEmpty()) return;
        g.setColour (col::ink);
        g.setFont (label (11.0f).withExtraKerningFactor (0.15f));
        g.drawText (title, 8, 6, getWidth() - 16, 14, juce::Justification::left);
        g.setColour (col::inkSoft);
        g.drawText (aside, 8, 6, getWidth() - 16, 14, juce::Justification::right);
    }
    static juce::Font label (float h) { return Fonts::label (h); }
    juce::Rectangle<int> content() const { return getLocalBounds().reduced (8).withTrimmedTop (title.isEmpty() ? 0 : 20); }
};

class Theme : public juce::LookAndFeel_V4
{
public:
    Theme()
    {
        setColour (juce::TextButton::textColourOffId, col::ink);
        setColour (juce::TextButton::textColourOnId, col::lcd);
        setColour (juce::TextButton::buttonColourId, col::button);
        setColour (juce::TextButton::buttonOnColourId, col::cyan);
        setColour (juce::TextEditor::backgroundColourId, col::lcd);
        setColour (juce::TextEditor::textColourId, col::cyan);
        setColour (juce::TextEditor::highlightColourId, col::lcdLine);
        setColour (juce::TextEditor::outlineColourId, col::lcdBorder);
        setColour (juce::TextEditor::focusedOutlineColourId, col::cyan);
        setColour (juce::CaretComponent::caretColourId, col::cyan);
        setColour (juce::ListBox::backgroundColourId, col::lcd);
        setColour (juce::ScrollBar::thumbColourId, col::dim);
        setColour (juce::TableHeaderComponent::backgroundColourId, col::panel);
        setColour (juce::TableHeaderComponent::textColourId, col::ink);
        setColour (juce::TableHeaderComponent::outlineColourId, col::panel);
        setColour (juce::PopupMenu::backgroundColourId, col::lcd);
        setColour (juce::PopupMenu::textColourId, col::cyan);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, col::lcdLine);
        setColour (juce::PopupMenu::highlightedTextColourId, col::amber);
        setColour (juce::TooltipWindow::backgroundColourId, col::lcd);
        setColour (juce::TooltipWindow::textColourId, col::cyan);
        setColour (juce::ComboBox::backgroundColourId, col::lcd);
        setColour (juce::ComboBox::textColourId, col::cyan);
        setColour (juce::ComboBox::outlineColourId, col::lcdBorder);
        setColour (juce::ComboBox::arrowColourId, col::cyan);
        setColour (juce::ComboBox::focusedOutlineColourId, col::cyan);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        if (b.getProperties()["tab"])                        // title-bar page tab
        {
            auto r = b.getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (b.getToggleState() ? col::cyan : (over ? col::tabBorder.withAlpha (0.5f) : juce::Colours::transparentBlack));
            g.fillRoundedRectangle (r, 2.0f);
            g.setColour (b.getToggleState() ? col::cyan : col::tabBorder);
            g.drawRoundedRectangle (r, 2.0f, 1.0f);
            return;
        }
        const bool hot = b.getProperties()["hot"];          // orange action button
        auto fill = hot ? col::orange : (b.getToggleState() ? col::cyan : col::button);
        if (over && ! down) fill = fill.brighter (0.06f);
        bevel (g, b.getLocalBounds().toFloat(), fill, hot ? col::orangeLight : col::buttonLight,
               hot ? col::orangeDark : col::chassisDark, ! down);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int h) override { return Fonts::label (juce::jmin (11.0f, h * 0.45f)).withExtraKerningFactor (0.08f); }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool down) override
    {
        g.setFont (getTextButtonFont (b, b.getHeight()));
        if (b.getProperties()["tab"]) g.setFont (Fonts::label (10.0f).withExtraKerningFactor (0.1f));
        g.setColour (b.getToggleState() ? col::lcd : (b.getProperties()["tab"] ? col::tabText : col::ink));
        g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (4, 2).translated (0, down ? 1 : 0), juce::Justification::centred, 2);
    }

    // Knob: dark cap, bevelled rim, coloured pointer; the value sits in an LCD chip below (see Knob).
    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) override
    {
        const auto r = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).withSizeKeepingCentre (56.0f, 56.0f);
        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillEllipse (r.translated (0, 2));
        g.setColour (col::knob);
        g.fillEllipse (r);
        g.setColour (col::knobRim);
        g.drawEllipse (r.reduced (1.5f), 3.0f);
        g.setColour (col::chassisDark);
        g.drawEllipse (r.reduced (1.5f), 1.0f);
        const float angle = a0 + pos * (a1 - a0);
        juce::Path p;
        p.addRoundedRectangle (-1.5f, -r.getHeight() * 0.5f + 5.0f, 3.0f, 20.0f, 1.5f);
        g.setColour (s.findColour (juce::Slider::thumbColourId));
        g.fillPath (p, juce::AffineTransform::rotation (angle).translated (r.getCentre()));
    }

    void fillTextEditorBackground (juce::Graphics& g, int w, int h, juce::TextEditor&) override { lcdBox (g, juce::Rectangle<float> (0, 0, (float) w, (float) h)); }
    void drawTextEditorOutline (juce::Graphics&, int, int, juce::TextEditor&) override {}

    void drawTableHeaderBackground (juce::Graphics& g, juce::TableHeaderComponent& h) override { g.fillAll (col::panel); juce::ignoreUnused (h); }
    void drawTableHeaderColumn (juce::Graphics& g, juce::TableHeaderComponent&, const juce::String& name, int, int w, int h, bool, bool, int) override
    {
        g.setColour (col::ink);
        g.setFont (Fonts::label (10.0f).withExtraKerningFactor (0.08f));
        g.drawText (name, 8, 0, w - 8, h, juce::Justification::centredLeft);
    }

    juce::Font getPopupMenuFont() override { return Fonts::screen (19.0f); }
    juce::Font getComboBoxFont (juce::ComboBox&) override { return Fonts::screen (18.0f); }
};
}
