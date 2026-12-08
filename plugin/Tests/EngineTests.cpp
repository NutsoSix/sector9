// Engine tests: drive Sector9Processor offline, the way a host would, and measure what comes out.
// Sector9Tests FIXTURES [AREA] runs every test, or one area: audio tools programs mod sessions interface.
// The tests themselves are in one file per area (*Tests.cpp); what they share is in TestHelpers.h.
#include "TestHelpers.h"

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
