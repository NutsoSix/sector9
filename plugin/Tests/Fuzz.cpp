// Disk reader fuzzer: damaged images must be refused or read, never crash, hang or exhaust memory.
//   Sector9Fuzz FIXTURE_DIR [cases] [seed] [first case]   (cases before the first are only generated: replays one fast)
// Each case mutates one fixture (byte flips, truncation, extreme field values, garbage behind a real
// signature), opens it from memory and decodes every sample. On a crash the failing input is saved as
// fuzz-crash.bin next to the fixtures, with its case number, so it can be replayed.
#include "../Source/Disk/DiskImage.h"
#include <cstdio>
#include <cstdlib>
#ifdef _WIN32
 #include <windows.h>
 #include <crtdbg.h>
#endif

namespace
{
juce::MemoryBlock current;
juce::File crashFile;
long long currentCase = -1;
const char* currentBase = "";

void saveCrash (const char* why)
{
    std::printf ("\nCRASH (%s) in case %lld, from %s; input saved to %s\n", why, currentCase, currentBase,
                 crashFile.getFullPathName().toRawUTF8());
    crashFile.replaceWithData (current.getData(), current.getSize());
    std::fflush (stdout);
}

#ifdef _WIN32
LONG WINAPI onCrash (EXCEPTION_POINTERS* e)
{
    char why[64];
    std::snprintf (why, sizeof (why), "exception 0x%08lX", e->ExceptionRecord->ExceptionCode);
    saveCrash (why);
    return EXCEPTION_EXECUTE_HANDLER;
}
int onCrtReport (int, char* message, int*)
{
    std::printf ("\n%s", message);
    saveCrash ("debug assertion");
    std::_Exit (3);
}
#endif

void mutate (juce::MemoryBlock& d, juce::Random& r)
{
    auto* p = (juce::uint8*) d.getData();
    const auto n = d.getSize();
    if (n == 0) return;
    const auto headerSpan = juce::jmin<size_t> (n, 65536);
    switch (r.nextInt (5))
    {
        case 0:     // a few byte flips where the structures are
            for (int k = 1 + r.nextInt (16); --k >= 0;) p[(size_t) r.nextInt ((int) headerSpan)] ^= (juce::uint8) (1 + r.nextInt (255));
            break;
        case 1:     // flips anywhere
            for (int k = 1 + r.nextInt (64); --k >= 0;) p[(size_t) r.nextInt ((int) juce::jmin<size_t> (n, INT32_MAX))] = (juce::uint8) r.nextInt (256);
            break;
        case 2:     // truncated image
            d.setSize ((size_t) r.nextInt ((int) juce::jmin<size_t> (n, INT32_MAX)) + 1);
            break;
        case 3:     // extreme values in 2- or 4-byte fields
        {
            static const juce::uint32 values[] = { 0, 1, 2, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFF6, 0xC000, 0x4000 };
            for (int k = 1 + r.nextInt (8); --k >= 0;)
            {
                const auto v = values[r.nextInt ((int) std::size (values))];
                const size_t at = (size_t) r.nextInt ((int) headerSpan) & ~(size_t) 1;
                const int len = r.nextBool() ? 2 : 4;
                const bool big = r.nextBool();
                for (int b = 0; b < len && at + (size_t) b < n; ++b)
                    p[at + (size_t) b] = (juce::uint8) (v >> (8 * (big ? len - 1 - b : b)));
            }
            break;
        }
        default:    // garbage that keeps the signature, so detection succeeds and parsing goes deep
        {
            const size_t keep = juce::jmin<size_t> (n, (size_t) (r.nextBool() ? 16 : 3 * 512));
            for (size_t i = keep; i < n; ++i) if (r.nextInt (8) == 0) p[i] = (juce::uint8) r.nextInt (256);
            break;
        }
    }
}
}

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    if (argc < 2) { std::printf ("usage: Sector9Fuzz FIXTURE_DIR [cases] [seed] [first case]\n       Sector9Fuzz --one INPUT NAME (replay a saved input as file NAME)\n"); return 2; }
    if (juce::String (argv[1]) == "--one" && argc > 3)
    {
        juce::MemoryBlock data;
        juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]).loadFileAsData (data);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        juce::String error;
        auto img = disk::open (data, argv[3], error);
        const double openMs = juce::Time::getMillisecondCounterHiRes() - t0;
        int loaded = 0;
        if (img != nullptr)
            for (auto& s : img->samples)
            {
                if (loaded >= 64) break;
                juce::AudioBuffer<float> buf;
                if (img->load (s, buf, error)) ++loaded;
            }
        std::printf ("%s: %s in %.0f ms; %d samples decoded, %.0f ms in all\n", argv[3], img != nullptr ? "opened" : "refused",
                     openMs, loaded, juce::Time::getMillisecondCounterHiRes() - t0);
        return 0;
    }
    const auto dir = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
    const long long cases = argc > 2 ? std::atoll (argv[2]) : 20000;
    const juce::int64 seed = argc > 3 ? std::atoll (argv[3]) : 1;
    const long long first = argc > 4 ? std::atoll (argv[4]) : 0;     // the first case opened: earlier ones only generated, to replay one
    crashFile = dir.getChildFile ("fuzz-crash.bin");
#ifdef _WIN32
    SetUnhandledExceptionFilter (onCrash);
    _CrtSetReportHook (onCrtReport);
    SetErrorMode (SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif

    struct Base { juce::String name; juce::MemoryBlock data; };
    std::vector<Base> bases;
    for (auto& f : dir.findChildFiles (juce::File::findFiles, false))
    {
        if (f.getFileName() == "manifest.json" || f.getFileName().startsWith ("fuzz")) continue;
        Base b { f.getFileName(), {} };
        f.loadFileAsData (b.data);
        bases.push_back (std::move (b));
    }
    // plus pure garbage at the sizes that select each format's floppy path
    for (size_t size : { (size_t) 737280, (size_t) 819200, (size_t) 1638400, (size_t) 4096 })
    {
        Base b { "garbage-" + juce::String ((juce::int64) size), {} };
        b.data.setSize (size, true);
        bases.push_back (std::move (b));
    }
    if (bases.empty()) { std::printf ("no fixtures in %s\n", dir.getFullPathName().toRawUTF8()); return 2; }

    juce::Random rng (seed);
    long long opened = 0, samples = 0, refused = 0, slow = 0, absurd = 0, zones = 0, badZones = 0;
    double worst = 0.0;
    for (currentCase = 0; currentCase < cases; ++currentCase)
    {
        const auto& base = bases[(size_t) rng.nextInt ((int) bases.size())];
        currentBase = base.name.toRawUTF8();
        current = base.data;
        if (base.name.startsWith ("garbage")) { auto* p = (juce::uint8*) current.getData(); for (size_t i = 0; i < current.getSize(); ++i) p[i] = (juce::uint8) rng.nextInt (256); }
        else for (int m = 1 + rng.nextInt (3); --m >= 0;) mutate (current, rng);
        if (currentCase < first) continue;

        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        try
        {
            juce::String error;
            auto img = disk::open (current, base.name, error);
            if (img == nullptr) ++refused;
            else
            {
                ++opened;
                for (auto& p : img->programs)
                    for (auto& z : p.zones)
                    {
                        ++zones;
                        const bool ok = img->find (z.sampleId) != nullptr && 0 <= z.loKey && z.loKey <= z.hiKey && z.hiKey <= 127
                                     && 1 <= z.loVel && z.loVel <= z.hiVel && z.hiVel <= 127 && z.root <= 127 && std::abs (z.tune) < 256.0;
                        if (! ok && ++badZones <= 5) std::printf ("bad zone in case %lld (%s): %s %d-%d vel %d-%d root %d tune %.1f%s\n", currentCase, currentBase,
                                                                  z.sampleId.toRawUTF8(), z.loKey, z.hiKey, z.loVel, z.hiVel, z.root, z.tune,
                                                                  img->find (z.sampleId) == nullptr ? " (no such sample)" : "");
                    }
                int k = 0;
                for (auto& s : img->samples)
                {
                    if (++k > 64) break;
                    if (s.frames > 64 * 1024 * 1024) { ++absurd; std::printf ("absurd length %d in case %lld (%s)\n", s.frames, currentCase, currentBase); continue; }
                    juce::AudioBuffer<float> buf;
                    if (img->load (s, buf, error)) ++samples;
                }
            }
        }
        catch (const std::bad_alloc&) { saveCrash ("out of memory"); return 1; }

        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        worst = juce::jmax (worst, ms);
        // An HFE capture is MFM-decoded bit by bit first: about 2 s under ASan for 1.6 MB, 0.2 s in Release.
        if (ms > (juce::String (currentBase).endsWithIgnoreCase (".hfe") ? 6000.0 : 2000.0))         {
            ++slow;
            const auto f = crashFile.getSiblingFile ("fuzz-slow-" + juce::String (currentCase) + ".bin");   // replay: Sector9Fuzz --one
            f.replaceWithData (current.getData(), current.getSize());
            std::printf ("slow: %.0f ms in case %lld (%s); input saved to %s\n", ms, currentCase, currentBase, f.getFullPathName().toRawUTF8());
        }
        if ((currentCase + 1) % 5000 == 0) std::printf ("%lld cases...\n", currentCase + 1);
    }
    std::printf ("%lld cases from %d fixtures: %lld opened (%lld samples decoded), %lld refused, %lld slow, %lld absurd lengths; %lld program zones, %lld bad; slowest %.0f ms\n",
                 cases, (int) bases.size(), opened, samples, refused, slow, absurd, zones, badZones, worst);
    return slow == 0 && absurd == 0 && badZones == 0 ? 0 : 1;
}
