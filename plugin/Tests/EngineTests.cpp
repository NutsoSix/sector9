// Engine tests: drive Sector9Processor offline, the way a host would, and measure what comes out.
// Sector9Tests FIXTURES [AREA] runs every test, or one area: audio tools programs mod sessions interface.
// The tests themselves are in one file per area (*Tests.cpp); what they share is in TestHelpers.h.
#include "TestHelpers.h"

// The app icon (plugin/Resources/icon.png, the standalone's exe icon): the title's orange 9 in Chakra Petch
// on a dark LCD inside the grey chassis. Drawn here, from the theme, so it can be drawn again after a style
// change: Sector9Tests --icon plugin/Resources/icon.png [preview.png]
static juce::Image drawIcon (int size)
{
    using namespace ui;
    const float s = (float) size;
    juce::Image img (juce::Image::ARGB, size, size, true);
    juce::Graphics g (img);
    auto outer = juce::Rectangle<float> (s, s).reduced (s * 0.03f);
    g.setGradientFill (juce::ColourGradient (col::chassisLight, 0.0f, outer.getY(), col::chassisDark, 0.0f, outer.getBottom(), false));
    g.fillRoundedRectangle (outer, s * 0.17f);
    g.setColour (col::bg.withAlpha (0.6f));
    g.drawRoundedRectangle (outer.reduced (s * 0.004f), s * 0.17f, s * 0.008f);
    auto screen = outer.reduced (s * 0.075f);
    g.setGradientFill (juce::ColourGradient (col::lcd.brighter (0.25f), 0.0f, screen.getY(), col::lcd.darker (0.4f), 0.0f, screen.getBottom(), false));
    g.fillRoundedRectangle (screen, s * 0.10f);
    {
        juce::Graphics::ScopedSaveState clip (g);                           // faint LCD rows
        juce::Path p; p.addRoundedRectangle (screen, s * 0.10f);
        g.reduceClipRegion (p);
        g.setColour (col::cyan.withAlpha (0.07f));
        for (float y = screen.getY(); y < screen.getBottom(); y += s / 40.0f) g.fillRect (screen.getX(), y, screen.getWidth(), s / 160.0f);
    }
    g.setColour (col::lcdBorder);
    g.drawRoundedRectangle (screen, s * 0.10f, s * 0.012f);
    const auto font = Fonts::label (s * 0.86f);
    juce::GlyphArrangement nine;
    nine.addLineOfText (font, "9", 0.0f, 0.0f);
    juce::Path glyph;
    nine.createPath (glyph);
    const auto gb = glyph.getBounds();
    glyph.applyTransform (juce::AffineTransform::translation (screen.getCentreX() - gb.getCentreX(), screen.getCentreY() - gb.getCentreY()));
    g.setColour (col::orange.withAlpha (0.35f));                           // glow, as a lit segment
    g.strokePath (glyph, juce::PathStrokeType (s * 0.03f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setGradientFill (juce::ColourGradient (col::orangeLight, 0.0f, glyph.getBounds().getY(), col::orange, 0.0f, glyph.getBounds().getBottom(), false));
    g.fillPath (glyph);
    return img;
}

static bool writePng (const juce::Image& img, const juce::File& f)
{
    f.deleteFile();
    juce::FileOutputStream os (f);
    return os.openedOk() && juce::PNGImageFormat().writeImageToStream (img, os);
}

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);       // a crash keeps every line printed before it
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    juce::ScopedJuceInitialiser_GUI juceInit;
    useTestPrefs();
    if (argc == 4 && juce::String (argv[1]) == "--write-session")
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]);
        Sector9Processor a;
        buildSession (a, fixtures);
        return juce::File::getCurrentWorkingDirectory().getChildFile (argv[3]).replaceWithText (sessionXml (a, fixtures)) ? 0 : 1;
    }
    if ((argc == 3 || argc == 4) && juce::String (argv[1]) == "--icon")
    {
        const auto cwd = juce::File::getCurrentWorkingDirectory();
        if (! writePng (drawIcon (1024), cwd.getChildFile (argv[2]))) return 1;
        if (argc == 4)                                                       // how it looks at 256, 48, 32 and 16 pixels
        {
            juce::Image sheet (juce::Image::ARGB, 256 + 48 + 32 + 16 + 40, 256, true);
            {
                juce::Graphics g (sheet);                                           // drawn when g goes (Direct2D images)
                g.fillAll (juce::Colours::white);
                int x = 0;
                const auto big = drawIcon (1024);                                   // scaled down, as the build makes the .ico
                for (int px : { 256, 48, 32, 16 }) { g.drawImageAt (big.rescaled (px, px, juce::Graphics::highResamplingQuality), x, 0); x += px + 10; }
            }
            if (! writePng (sheet, cwd.getChildFile (argv[3]))) return 1;
        }
        return 0;
    }
    if (argc == 4 && juce::String (argv[1]) == "--snapshot")
        return snapshots (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]), juce::File::getCurrentWorkingDirectory().getChildFile (argv[3]));

    const juce::String only = argc > 2 ? juce::String (argv[2]) : juce::String();
    const std::pair<const char*, void (*) (int, char**)> areas[] = {
        { "audio", testAudio },
        { "tools", testTool },
        { "programs", testProgram },
        { "mod", testModMidi },
        { "sessions", testSession },
        { "interface", testInterface },
    };
    bool known = only.isEmpty();
    for (auto [name, run] : areas)
        if (only.isEmpty() || only == name) { known = true; run (argc, argv); }
    if (! known) { std::printf ("unknown area %s (one of: %s)\n", only.toRawUTF8(), "audio tools programs mod sessions interface"); return 2; }

    check (renderAllocs.load() == 0, "no heap allocation or free on the audio thread in any test render: " + juce::String (renderAllocs.load()));

    std::printf ("\n%d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
