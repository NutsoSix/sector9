// Disk reader tests: the C++ readers must find exactly what the Python readers find.
// Fixtures and manifest come from tools/make_fixtures.py:
//   python tools/make_fixtures.py out/fixtures [folder of real .efe files]
//   Sector9DiskTests out/fixtures
#include <set>
#include "../Source/Disk/DiskImage.h"
#include <cstdio>

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    // --dump IMAGE: what the C++ reader sees on any disk (samples, then programs with their zones)
    if (argc == 3 && juce::String (argv[1]) == "--dump")
    {
        juce::String error;
        auto img = disk::open (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]), error);
        if (img == nullptr) { std::printf ("cannot open: %s\n", error.toRawUTF8()); return 1; }
        std::printf ("%s | %s | %d samples, %d programs\n", img->format.toRawUTF8(), img->label.toRawUTF8(), (int) img->samples.size(), (int) img->programs.size());
        for (auto& n : img->notes) std::printf ("note: %s\n", n.toRawUTF8());
        for (auto& s : img->samples)
            std::printf ("S %-28s rate %6.0f root %3d frames %7d loop %d..%d type %d dwell %d%s\n", s.id.toRawUTF8(), s.rate, s.root, s.frames,
                         s.loopStart, s.loopEnd, s.loopType, s.dwellMs, s.rightId.isNotEmpty() ? " stereo" : "");
        for (auto& p : img->programs)
        {
            std::printf ("P %s (%d zones)%s%s\n", p.id.toRawUTF8(), (int) p.zones.size(), p.note.isNotEmpty() ? " note: " : "", p.note.toRawUTF8());
            for (auto& z : p.zones)
                std::printf ("    %-28s keys %3d-%3d vel %3d-%3d root %3d tune %+.2f\n", z.sampleId.toRawUTF8(), z.loKey, z.hiKey, z.loVel, z.hiVel, z.root, z.tune);
        }
        return 0;
    }
    if (argc != 2) { std::printf ("usage: Sector9DiskTests FIXTURE_DIR | --dump IMAGE\n"); return 2; }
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
            // Ensoniq patch 0: zones from the layer maps (Python) against zones from the wavesamples (C++)
            juce::String error;
            const auto base = key.upToLastOccurrenceOf ("#", false, false);
            const auto path = images->getProperty (base + "#path").toString();
            auto img = disk::open (path.isNotEmpty() ? juce::File (path) : dir.getChildFile (base), error);
            // value: { program id: [ {id, lo, hi} ] }, one entry per instrument
            auto* byProgram = prop.value.getDynamicObject();
            for (auto& entry : byProgram->getProperties())
            {
                const auto* want = entry.value.getArray();
                const auto* prog = img != nullptr ? img->findProgram (entry.name.toString()) : nullptr;
                if (want->isEmpty()) { check (prog == nullptr, key + " " + entry.name.toString() + ": no sounding layers, no program"); continue; }
                bool same = prog != nullptr && (int) prog->zones.size() == want->size();
                juce::String where = prog == nullptr ? " - no such program" : (same ? "" : " - C++ has " + juce::String ((int) prog->zones.size()));
                for (int i = 0; same && i < want->size(); ++i)
                {
                    where = " - first difference at zone " + juce::String (i);
                    const auto& z = prog->zones[(size_t) i];
                    const auto& w = (*want)[i];
                    same = z.sampleId.endsWith (w["id"].toString()) && z.loKey == (int) w["lo"] && z.hiKey == (int) w["hi"]
                        && z.onRelease == (bool) w["up"]
                        && (! w.hasProperty ("vlo") || (z.loVel == (int) w["vlo"] && z.hiVel == (int) w["vhi"]))
                        && (! w.hasProperty ("kt") || (std::abs (z.keyTrack - (double) w["kt"]) < 1e-9 && z.panMode == (int) w["pm"]
                                                       && std::abs (z.tune - (double) w["tune"]) < 1e-9))
                        && z.channel == (w.hasProperty ("ch") ? (int) w["ch"] : 0);
                    if (same && w.hasProperty ("em"))                // E-mu: root, tune, pan, nontranspose, loop off
                    {
                        const auto& em = w["em"];
                        same = z.root == (int) em["root"] && std::abs (z.tune - (double) em["tune"]) < 1e-9
                               && std::abs (z.pan - (float) (double) em["pan"]) < 1e-6f
                               && z.fixedPitch == (bool) em["fix"] && z.playMode == (int) em["pm"]
                               && z.velFade == (int) em["vf"] && z.fadeMid == (int) em["mid"]
                               && std::abs (z.envAttack - (double) em["env"]["a"]) < 1e-4 && std::abs (z.envHold - (double) em["env"]["h"]) < 1e-4
                               && std::abs (z.envDecay - (double) em["env"]["d"]) < 1e-4 && std::abs (z.envSustain - (double) em["env"]["s"]) < 1e-4
                               && std::abs (z.envRelease - (double) em["env"]["r"]) < 1e-4
                               && std::abs (z.level - (double) em["lvl"]) < 1e-5;
                    }
                    if (same && w.hasProperty ("kz"))                // Kurzweil: root, tune, fixed pitch, level
                    {
                        const auto& kz = w["kz"];
                        same = z.root == (int) kz["root"] && std::abs (z.tune - (double) kz["tune"]) < 1e-6
                               && z.fixedPitch == (bool) kz["fix"] && std::abs (z.level - (double) kz["lvl"]) < 1e-5;
                        const auto& env = kz["env"];
                        if (same && env.isObject())
                            same = std::abs (z.envAttack - (double) env["a"]) < 1e-4 && std::abs (z.envHold - (double) env["h"]) < 1e-4
                                   && std::abs (z.envDecay - (double) env["d"]) < 1e-3 * juce::jmax (1.0, (double) env["d"])
                                   && std::abs (z.envSustain - (double) env["s"]) < 1e-5 && std::abs (z.envRelease - (double) env["r"]) < 1e-4;
                        else if (same)
                            same = z.envAttack < 0.0f;
                        if (same)
                            same = std::abs (z.pan - (double) kz["pan"]) < 1e-5;
                        if (same)
                            same = kz["vel"].isVoid() || kz["vel"].isUndefined() ? ! z.ownVel
                                                                                  : z.ownVel && std::abs (z.velTrackDb - (double) kz["vel"]) < 1e-6;
                    }
                    if (same && w.hasProperty ("s9"))                // S900: tune, loudness, transpose off, one-shot, crossfade
                    {
                        const auto& s9 = w["s9"];
                        same = std::abs (z.tune - (double) s9["tune"]) < 1e-9
                               && std::abs (juce::Decibels::gainToDecibels (z.level, -200.0f) - (float) (double) s9["db"]) < 1e-3f
                               && z.fixedPitch == (bool) s9["fix"] && z.playMode == (int) s9["pm"] && z.velFade == (int) s9["vf"]
                               && (s9["mid"].isVoid() || z.fadeMid == (int) s9["mid"]);
                    }
                }
                if (same) where.clear();
                else if (prog != nullptr && where.contains ("zone "))
                {
                    const int i = where.fromLastOccurrenceOf (" ", false, false).getIntValue();
                    const auto& z = prog->zones[(size_t) i];
                    where << " (C++: " << z.sampleId << " " << z.loKey << "-" << z.hiKey << " vel " << z.loVel << "-" << z.hiVel
                          << " tune " << z.tune << " dB " << juce::Decibels::gainToDecibels (z.level, -200.0f) << " fix " << (int) z.fixedPitch
                          << " pm " << z.playMode << " vf " << z.velFade << " mid " << z.fadeMid << " root " << z.root << " pan " << z.pan << "; Python: "
                          << juce::JSON::toString ((*want)[i], true) << ")";
                }
                check (same, key + " " + entry.name.toString() + ": zones agree with the Python reader (" + juce::String (want->size()) + " zones)" + where);
                ++zonesChecked;
            }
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
                 && kit->zones[2].pan == -1.0f && kit->zones[3].playMode == 4 && kit->zones[0].pan == 0.0f && kit->zones[0].playMode == 0
                 && kit->note.contains ("1 zone"),
               "akai_hd.iso: program KIT, 4 zones with keys, velocity split and tune; the zone naming a missing sample dropped and noted");
        auto ens = disk::open (dir.getChildFile ("ensoniq.img"), error);
        int zones = 0, programs = ens != nullptr ? (int) ens->programs.size() : 0;
        if (ens != nullptr) for (auto& p : ens->programs) for (auto& z : p.zones) zones += ens->find (z.sampleId) != nullptr ? 1 : 0;
        check (programs > 0 && zones > 0, "ensoniq.img: instruments read as programs (" + juce::String (programs) + ", " + juce::String (zones) + " zones)");
        bool split = false;
        if (ens != nullptr)
            for (auto& p : ens->programs)
            {
                bool soft = false, hard = false;
                for (auto& z : p.zones) { soft |= z.loVel == 1 && z.hiVel == 63; hard |= z.loVel == 64 && z.hiVel == 127 && z.loKey == 21 && z.hiKey == 108; }
                split |= soft && hard;
            }
        check (split, "ensoniq.img: patch 0 plays layer 1 below velocity 64 and layer 2 from 64 (layer velocity ranges)");
        // A factory instrument with a key-up layer: TAK PIANO's patch 3 adds layer 5 on key-up.
        for (auto& prop : images->getProperties())
            if (prop.name.toString().contains ("TAK PIANO") && prop.name.toString().endsWith ("#path"))
            {
                auto tak = disk::open (juce::File (prop.value.toString()), error);
                int up3 = 0, up0 = 0;
                if (tak != nullptr)
                    for (auto& p : tak->programs)
                        for (auto& z : p.zones) (p.name.endsWith ("[P3]") ? up3 : up0) += z.onRelease ? 1 : 0;
                check (up3 > 0 && up0 == 0, "TAK PIANO: patch 3's key-up layer reads as release zones (" + juce::String (up3) + "), other patches have none");
            }
        auto s9 = disk::open (dir.getChildFile ("s900.img"), error);
        const auto* piano = s9 != nullptr ? s9->findProgram ("P:A/VOLUME 001/PIANO") : nullptr;
        const auto* zap = s9 != nullptr ? s9->find ("A/VOLUME 001/ZAP") : nullptr;
        auto zone = [piano] (int i) -> const disk::Zone& { return piano->zones[(size_t) i]; };
        check (s9 != nullptr && s9->format.contains ("S900") && zap != nullptr && zap->loopType == 1 && zap->reverse
                 && zap->loopStart == 4000 && zap->loopEnd == 5999,
               "s900.img: an S900 floppy; ZAP's alternate loop runs back from the end point, reversed");
        check (piano != nullptr && piano->zones.size() == 5
                 && zone (0).sampleId.endsWith ("PIANO SOFT") && zone (0).hiVel == 63 && std::abs (zone (0).tune - 1.0) < 1e-9
                 && zone (1).sampleId.endsWith ("PIANO LOUD") && zone (1).loVel == 64 && std::abs (zone (1).level - juce::Decibels::decibelsToGain (3.0f)) < 1e-4f
                 && zone (2).velFade == 2 && zone (2).fadeMid == 80 && zone (3).velFade == 1 && std::abs (zone (3).tune + 0.5) < 1e-9
                 && zone (4).loKey == 97 && zone (4).fixedPitch && zone (4).playMode == 4 && ! zone (0).fixedPitch,
               "s900.img: program PIANO: velocity switch, crossfade with its 50 % point, 1/16-semitone tune, 0.375 dB loudness, constant pitch, one-shot");
        auto r7 = disk::open (dir.getChildFile ("roland_cd.iso"), error);
        const auto* kitP = r7 != nullptr ? r7->findProgram ("P:0") : nullptr;
        const auto* strP = r7 != nullptr ? r7->findProgram ("P:1") : nullptr;
        check (kitP != nullptr && strP != nullptr && kitP->name == "DRM:Kit" && kitP->folder == "Patches / DRM" && kitP->zones.size() == 4
                 && kitP->zones[2].pan == -1.0f && kitP->zones[3].pan == 1.0f && strP->zones[0].pan == 0.0f && strP->zones[0].tune == 2.0
                 && strP->zones[0].panMode == 1 && kitP->zones[2].panMode == 0 && kitP->zones[0].keyTrack == 0.0 && kitP->zones[1].keyTrack == 1.0,
               "roland_cd.iso: S-7xx patches: stereo slots panned -32 / +32 play hard left / right; pan 33 is random per hit; "
               "slot tune; pitch key follow 0/8 (fixed) and 8/8");
        const auto* perf = r7 != nullptr ? r7->findProgram ("F:0") : nullptr;
        juce::String partsText;
        if (perf != nullptr)
            for (auto& part : perf->parts)
                partsText << part.patch << "/" << part.channel << "/" << part.loKey << "-" << part.hiKey << ";";
        check (perf != nullptr && partsText == "DRM:Kit/1/21-108;STR:Strings/2/60-108;",
               "roland_cd.iso: performance CMB:Split lists the parts that play (" + partsText + "), not the part that receives no MIDI");
        if (const auto real = images->getProperty ("real/northstar.iso#path").toString(); real.isNotEmpty() && juce::File (real).existsAsFile())
        {
            // On the Drumscapes CD every performance lists its parts, each within the documented ranges, and every
            // zone is on one of its parts' channels.
            auto cd = disk::open (juce::File (real), error);
            int perfs = 0, bad = 0, partCount = 0;
            for (auto& pr : cd != nullptr ? cd->programs : std::vector<disk::Program>())
            {
                if (! pr.id.startsWith ("F:")) continue;
                ++perfs;
                partCount += (int) pr.parts.size();
                std::set<int> chans;
                for (auto& part : pr.parts)
                {
                    chans.insert (part.channel);
                    bad += (part.channel < 1 || part.channel > 16 || part.loKey < 21 || part.hiKey > 108 || part.loKey > part.hiKey || part.patch.isEmpty()) ? 1 : 0;
                }
                bad += pr.parts.empty() ? 1 : 0;
                for (auto& z : pr.zones) bad += chans.count (z.channel) == 0 ? 1 : 0;
            }
            check (perfs == 171 && bad == 0, "northstar.iso: all " + juce::String (perfs) + " performances list their parts (" + juce::String (partCount)
                                                 + " in all), in range, covering every zone's channel; problems: " + juce::String (bad));
        }
        {
            // S-7xx floppies: a set of two read from either disk (BS:Low runs from disk 1 into disk 2), its
            // performance on channels 1 and 10; disk 2 alone reads what it holds and names the disk it lacks.
            auto one = disk::open (dir.getChildFile ("roland_set_1.out"), error);
            auto two = disk::open (dir.getChildFile ("roland_set_2.out"), error);
            const auto* band = one != nullptr ? one->findProgram ("F:0") : nullptr;
            juce::String parts;
            if (band != nullptr) for (auto& part : band->parts) parts << part.patch << "/" << part.channel << "/" << part.loKey << "-" << part.hiKey << ";";
            const auto* low = one != nullptr ? one->find ("0000") : nullptr;
            std::vector<juce::int16> a, b;
            const bool same = low != nullptr && two != nullptr && two->find ("0000") != nullptr
                              && one->pcm (*low, a, error) && two->pcm (*two->find ("0000"), b, error) && a == b && a.size() == 30000;
            check (one != nullptr && two != nullptr && one->format.contains ("disk 1 of a set (disk 2 found") && one->label == "MLT:Band Set"
                     && same && parts == "BS:Bass/1/36-108;DRM:Kit/10/21-108;",
                   "roland_set_1/2.out: an S-7xx floppy set read from either disk, a sample across both; performance parts " + parts);
            const auto alone = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector9-set-alone");
            alone.deleteRecursively();
            alone.createDirectory();
            dir.getChildFile ("roland_set_2.out").copyFileTo (alone.getChildFile ("roland_set_2.out"));
            juce::StringArray ids;
            {
                auto lone = disk::open (alone.getChildFile ("roland_set_2.out"), error);
                if (lone != nullptr) for (auto& s : lone->samples) ids.add (s.id);
                check (lone != nullptr && ids.joinIntoString (",") == "0001" && lone->notes.size() == 4
                         && lone->notes[0] == "BS:Low: its audio is on disk 1 of the set, not found next to this file"
                         && lone->findProgram ("P:1") == nullptr && lone->findProgram ("P:0") != nullptr && lone->findProgram ("P:0")->zones.size() == 1,
                       "roland_set_2.out alone: only BS:High (" + ids.joinIntoString (",") + "), the rest noted; the kit, all on disk 1, is left out");
            }
            alone.deleteRecursively();
        }
        {
            // E-mu (test_emu_reader.build): what the manifest cannot say
            auto e = disk::open (dir.getChildFile ("emu.iso"), error);
            const auto* two = e != nullptr ? e->findProgram ("P:1/1/0") : nullptr;
            const auto* linked = e != nullptr ? e->findProgram ("P:1/1/1") : nullptr;
            const auto* wheel = e != nullptr ? e->findProgram ("P:1/1/5") : nullptr;
            const auto* pair = e != nullptr ? e->find ("1/1/002L|") : nullptr;
            juce::AudioBuffer<float> buf;
            juce::String err;
            check (e != nullptr && e->format.startsWith ("E-mu") && e->notes.joinIntoString ("|").contains ("'SOMETHING ELSE' not read")
                     && two != nullptr && two->note.isEmpty() && two->folder == "TEST FOLDER / Bank One" && two->name == "Two Layers"
                     && linked != nullptr && linked->zones.size() == 5 && wheel != nullptr && wheel->zones.size() == 4
                     && wheel->note == "realtime crossfade not played: both layers sound"
                     && e->findProgram ("P:1/1/4") != nullptr && std::abs (e->findProgram ("P:1/1/4")->zones[0].envDecay - 3.62f) < 1e-4
                     && std::abs (e->findProgram ("P:1/1/4")->zones[0].envSustain - 64.0f / 127.0f) < 1e-6
                     && e->findProgram ("P:1/4/0") != nullptr && e->findProgram ("P:1/4/0")->zones.size() == 2
                     && e->findProgram ("P:1/4/0")->zones[0].sampleId == "1/4/002L|" && std::abs (e->findProgram ("P:1/4/0")->zones[0].tune - 12.3) < 1e-9
                     && e->findProgram ("P:1/4/0")->note == "voices at -96 dB (brought in by a controller) not played"
                     && e->findProgram ("P:1/1/2") == nullptr && e->findProgram ("P:1/3/0") != nullptr
                     && pair != nullptr && pair->rightId == "1/1/002R" && e->load (*pair, buf, err) && buf.getNumChannels() == 2 && buf.getNumSamples() == 4000,
                   "emu.iso: bank in another format noted; Emulator Three bank read; presets named in their bank's folder; links "
                   "chained (and a loop stopped); realtime crossfade noted; a preset with no sample left out; a stereo sample loads as a pair");
            const auto* mono = e != nullptr ? e->find ("1/1/001") : nullptr;
            const auto* st = e != nullptr ? e->find ("1/1/002L") : nullptr;
            check (mono != nullptr && mono->loopType == 0 && mono->loopStart == 1000 && mono->loopEnd == 2999 && mono->root == 60
                     && st != nullptr && st->loopType == 2 && st->rate == 32000 && st->root == 48 && e->find ("1/1/005") == nullptr,
                   "emu.iso: loop in release plays on looping, without it the loop ends at key-up; roots from the first zone; out-of-range rate left out");
        }
        {
            // Kurzweil (test_kurz_reader.build): what the manifest cannot say
            auto k = disk::open (dir.getChildFile ("krz_disc.iso"), error);
            auto fl = disk::open (dir.getChildFile ("krz_floppy.img"), error);
            auto bare = disk::open (dir.getChildFile ("krz_demo.krz"), error);
            const auto* pair = k != nullptr ? k->find ("2/201L|") : nullptr;
            const auto* stereo = k != nullptr ? k->findProgram ("P:2/2") : nullptr;
            const auto* rom = k != nullptr ? k->findProgram ("P:2/5") : nullptr;
            juce::AudioBuffer<float> buf;
            juce::String err;
            check (k != nullptr && k->format == "Kurzweil K2000 / K2500 / K2600 disc (KMSI)" && k->notes.joinIntoString ("|").contains ("NOTBANK.KRZ: not a PRAM bank")
                     && fl != nullptr && fl->format == "Kurzweil K2000 / K2500 / K2600 disc" && bare != nullptr && bare->format == "Kurzweil K2000 bank"
                     && stereo != nullptr && stereo->zones.size() == 1 && stereo->zones[0].sampleId == "2/201L|"
                     && stereo->note == "layers using keymaps not on the disc (ROM) left out" && stereo->folder == "BANKS/DEMO.KRZ" && rom == nullptr
                     && pair != nullptr && pair->rightId == "2/201R" && k->load (*pair, buf, err) && buf.getNumChannels() == 2 && buf.getNumSamples() == 2000,
                   "krz: KMSI FAT16 disc, DOS floppy, bare bank; a file that is no bank noted; a stereo layer plays the pair; "
                   "a ROM layer noted; a program of ROM samples only left out");
            auto raw = disk::open (dir.getChildFile ("krz_disc.bin"), error);
            const auto* one = k != nullptr ? k->findProgram ("P:2/1") : nullptr;
            const auto* drums = k != nullptr ? k->findProgram ("P:2/3") : nullptr;
            check (raw != nullptr && raw->format == "Kurzweil K2000 / K2500 / K2600 disc (KMSI) (CD .bin)" && raw->samples.size() == k->samples.size()
                     && one != nullptr && std::abs (one->zones[0].envAttack - 0.2f) < 1e-6f && std::abs (one->zones[0].envRelease - 0.5f) < 1e-6f
                     && std::abs (one->zones[0].envSustain - juce::Decibels::decibelsToGain (-18.07f)) < 1e-5f
                     && drums != nullptr && drums->zones[0].envAttack < 0.0f,
                   "krz: a raw CD .bin reads as the disc; a layer's amp envelope (attack 0.2 s, decay to 50 % = -18.07 dB, release 0.5 s); "
                   "a Natural layer keeps the keys pad ENV");
        }
        auto r12 = disk::open (dir.getChildFile ("roland12.out"), error);
        const auto* patch = r12 != nullptr ? r12->findProgram ("P:1") : nullptr;
        check (patch != nullptr && patch->zones.size() == 2 && patch->zones[0].sampleId == "I11" && patch->zones[0].loKey == 12
                 && patch->zones[0].hiKey == 59 && patch->zones[1].sampleId == "I13" && patch->zones[1].loKey == 60 && patch->zones[1].hiKey == 120,
               "roland12.out: S-550 patch PIANO SPLIT (Normal) maps I11 below C4 and I13 from C4, over C0-C9");
        const auto* vsw = r12 != nullptr ? r12->findProgram ("P:2") : nullptr;
        check (vsw != nullptr && vsw->zones.size() == 2 && vsw->zones[0].sampleId == "I11" && vsw->zones[0].hiVel == 63
                 && vsw->zones[1].sampleId == "I13" && vsw->zones[1].loVel == 64,
               "roland12.out: V-Sw patch plays map 1 below velocity 64 and map 2 from 64");
        const auto* xf = r12 != nullptr ? r12->findProgram ("P:3") : nullptr;
        check (xf != nullptr && xf->zones.size() == 2 && xf->zones[0].sampleId == "I11" && xf->zones[0].velFade == 2
                 && xf->zones[1].sampleId == "I13" && xf->zones[1].velFade == 1,
               "roland12.out: X-Fade patch fades the 1st tone out and the 2nd in with velocity");
        const auto* un = r12 != nullptr ? r12->findProgram ("P:4") : nullptr;
        check (un != nullptr && un->zones.size() == 2 && un->zones[0].sampleId == "I11" && un->zones[1].sampleId == "I11"
                 && std::abs (un->zones[0].tune + 12.0) < 1e-9 && std::abs (un->zones[1].tune - (-12.0 + 0.20)) < 1e-9
                 && std::abs (un->zones[0].level - 0.7071f) < 1e-4f,
               "roland12.out: Unison patch plays the 1st tone twice, one detuned 20 cents, an octave down (shift -1)");
        auto r50 = disk::open (dir.getChildFile ("roland50.out"), error);
        const auto* p50 = r50 != nullptr ? r50->findProgram ("P:1") : nullptr;
        check (r50 != nullptr && r50->format.contains ("S-50 ") && r50->programs.size() == 1 && p50 != nullptr && p50->zones.size() == 2
                 && p50->zones[0].sampleId == "I13" && p50->zones[0].loKey == 0 && p50->zones[0].hiKey == 59
                 && p50->zones[1].sampleId == "I11" && p50->zones[1].loKey == 60 && p50->zones[1].hiKey == 127,
               "roland50.out: read as an S-50 disk, 512-byte patch with index = MIDI note");
    }

    juce::String error;
    check (disk::open (dir.getChildFile ("manifest.json"), error) == nullptr && error.isNotEmpty(), "a non-disk file is refused with a reason");

    std::printf ("%d passed, %d failed (%d samples and %d instruments compared with the Python readers)\n", passed, failed, samplesChecked, zonesChecked);
    return failed == 0 ? 0 : 1;
}
