// Disk reader tests: the C++ readers must find exactly what the Python readers find.
// Fixtures and manifest come from tools/make_fixtures.py:
//   python tools/make_fixtures.py out/fixtures [folder of real .efe files]
//   Sector9DiskTests out/fixtures
#include "../Source/Disk/DiskImage.h"
#include <cstdio>

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    if (argc != 2) { std::printf ("usage: Sector9DiskTests FIXTURE_DIR\n"); return 2; }
    const juce::File dir (juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]));
    const auto manifest = juce::JSON::parse (dir.getChildFile ("manifest.json"));
    auto* images = manifest.getDynamicObject();
    if (images == nullptr) { std::printf ("no manifest.json in %s\n", dir.getFullPathName().toRawUTF8()); return 2; }

    int passed = 0, failed = 0, samplesChecked = 0, zonesChecked = 0;
    auto check = [&] (bool ok, const juce::String& what)
    {
        if (! ok) std::printf ("FAIL  %s\n", what.toRawUTF8());
        (ok ? passed : failed)++;
    };

    for (auto& prop : images->getProperties())
    {
        const auto key = prop.name.toString();
        if (key.endsWith ("#path")) continue;
        if (key.endsWith ("#zones"))
        {
            // Ensoniq layer 1: zones from the key map (Python) against zones from the wavesamples (C++)
            juce::String error;
            auto img = disk::open (juce::File (images->getProperty (key.upToLastOccurrenceOf ("#", false, false) + "#path").toString()), error);
            const auto* want = prop.value.getArray();
            const auto* prog = img != nullptr && ! img->programs.empty() ? &img->programs[0] : nullptr;
            bool same = prog != nullptr && (int) prog->zones.size() == want->size();
            for (int i = 0; same && i < want->size(); ++i)
            {
                const auto& z = prog->zones[(size_t) i];
                const auto& w = (*want)[i];
                same = z.sampleId == w["id"].toString() && z.loKey == (int) w["lo"] && z.hiKey == (int) w["hi"];
            }
            check (same, key + ": layer-1 zones agree with the key map (" + juce::String (want->size()) + " zones)");
            ++zonesChecked;
            continue;
        }
        const juce::File file = key.startsWith ("real/") ? juce::File (images->getProperty (key + "#path").toString())
                                                         : dir.getChildFile (key);
        juce::String error;
        auto img = disk::open (file, error);
        check (img != nullptr, key + ": opens (" + error + ")");
        if (img == nullptr) continue;

        const auto* expected = prop.value.getArray();
        int mono = 0;
        for (auto& s : img->samples) mono += s.rightId.isEmpty() ? 1 : 0;
        check (mono == expected->size(), key + ": " + juce::String (mono) + " samples, Python found " + juce::String (expected->size()));

        for (auto& e : *expected)
        {
            const auto id = e["id"].toString();
            const auto* s = img->find (id);
            check (s != nullptr, key + ": has " + id);
            if (s == nullptr) continue;
            std::vector<juce::int16> pcm;
            const bool ok = img->pcm (*s, pcm, error);
            const auto hash = juce::String::toHexString ((juce::int64) disk::fnv1a (pcm)).paddedLeft ('0', 16);
            const bool same = ok && (int) s->rate == (int) e["rate"] && s->root == (int) e["root"]
                           && s->loopStart == (int) e["loopStart"] && s->loopEnd == (int) e["loopEnd"]
                           && s->frames == (int) e["frames"] && (int) pcm.size() == s->frames && hash == e["hash"].toString();
            check (same, key + " " + id + ": got rate " + juce::String (s->rate) + " root " + juce::String (s->root)
                         + " loop " + juce::String (s->loopStart) + ".." + juce::String (s->loopEnd) + " frames " + juce::String (s->frames)
                         + " hash " + hash + "; expected " + juce::JSON::toString (e, true));
            ++samplesChecked;
        }
    }

    // Stereo pairs are offered as one more entry, left and right in their channels.
    for (auto [file, name] : { std::pair { "akai_hd.iso", "CHOIR (stereo)" }, std::pair { "roland_cd.iso", "PAD:Wide Pad (stereo)" } })
    {
        juce::String error;
        auto img = disk::open (dir.getChildFile (file), error);
        const disk::SampleInfo* st = nullptr;
        if (img != nullptr) for (auto& s : img->samples) if (s.name == name) st = &s;
        juce::AudioBuffer<float> buf;
        check (st != nullptr && img->load (*st, buf, error) && buf.getNumChannels() == 2 && buf.getNumSamples() == st->frames,
               juce::String (file) + ": stereo entry " + name);
    }

    // Loop types reach the engine: an Akai timed loop, and the Roland 12-bit "ALT LOOP" tone (alternate).
    {
        juce::String error;
        auto img = disk::open (dir.getChildFile ("akai_hd.iso"), error);
        const disk::SampleInfo* bell = nullptr;
        if (img != nullptr) for (auto& s : img->samples) if (s.name == "BELL") bell = &s;
        check (bell != nullptr && bell->loopType == 3 && bell->dwellMs == 250 && bell->loopStart == 3500,
               "akai_hd.iso: BELL's 250 ms timed loop reads as a timed loop");
    }
    {
        juce::String error;
        auto img = disk::open (dir.getChildFile ("roland12.out"), error);
        const auto* alt = img != nullptr ? img->find ("I13") : nullptr;
        check (alt != nullptr && alt->loopType == 1 && alt->loopStart >= 0, "roland12.out: ALT LOOP tone reads as an alternate loop");
    }

    // Programs: Akai keygroups with velocity zones, an Ensoniq instrument's layer 1, a Roland patch.
    {
        juce::String error;
        auto akai = disk::open (dir.getChildFile ("akai_hd.iso"), error);
        const auto* kit = akai != nullptr ? akai->findProgram ("P:A/LIVE/KIT") : nullptr;
        auto has = [&] (const disk::Program* p, const char* sample, int lo, int hi, int vlo, int vhi, double tune)
        {
            if (p != nullptr)
                for (auto& z : p->zones)
                    if (z.sampleId.endsWith (sample) && z.loKey == lo && z.hiKey == hi && z.loVel == vlo && z.hiVel == vhi && std::abs (z.tune - tune) < 1e-9)
                        return true;
            return false;
        };
        check (kit != nullptr && kit->zones.size() == 4
                 && has (kit, "/AMEN 1", 36, 36, 1, 127, 0.0) && has (kit, "/STR LONG", 48, 59, 1, 127, 0.0)
                 && has (kit, "/BELL", 60, 60, 1, 63, 2.0) && has (kit, "/AMEN 1", 60, 60, 64, 127, -10.0)
                 && kit->note.contains ("1 zone"),
               "akai_hd.iso: program KIT, 4 zones with keys, velocity split and tune; the zone naming a missing sample dropped and noted");
        auto ens = disk::open (dir.getChildFile ("ensoniq.img"), error);
        int zones = 0, programs = ens != nullptr ? (int) ens->programs.size() : 0;
        if (ens != nullptr) for (auto& p : ens->programs) for (auto& z : p.zones) zones += ens->find (z.sampleId) != nullptr ? 1 : 0;
        check (programs > 0 && zones > 0, "ensoniq.img: instruments read as programs (" + juce::String (programs) + ", " + juce::String (zones) + " zones)");
        auto r12 = disk::open (dir.getChildFile ("roland12.out"), error);
        const auto* patch = r12 != nullptr ? r12->findProgram ("P:1") : nullptr;
        check (patch != nullptr && patch->zones.size() == 2 && patch->zones[0].sampleId == "I11" && patch->zones[0].hiKey == 59
                 && patch->zones[1].sampleId == "I13" && patch->zones[1].loKey == 60 && patch->zones[1].hiKey == 108,
               "roland12.out: patch PIANO SPLIT maps I11 below C4 and I13 from C4");
    }

    juce::String error;
    check (disk::open (dir.getChildFile ("manifest.json"), error) == nullptr && error.isNotEmpty(), "a non-disk file is refused with a reason");

    std::printf ("%d passed, %d failed (%d samples and %d instruments compared with the Python readers)\n", passed, failed, samplesChecked, zonesChecked);
    return failed == 0 ? 0 : 1;
}
