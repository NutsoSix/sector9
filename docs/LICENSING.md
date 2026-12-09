# Licensing SECTOR-9: the options

**Decided 2026-12-08: option B, the GNU AGPLv3, from v0.3.0.** The rest of this page is the comparison
that led to it, kept for reference.

Written 2026-12-08 to help decide SECTOR-9's own licence before any build is given to anyone. It is a
summary of the licences involved, not legal advice: for selling, or if anything here is unclear, ask a
lawyer who knows software licences. Licence terms change; the sources are listed at the end.

## What SECTOR-9 is built from

| Part | Licence | What it asks of SECTOR-9 |
|---|---|---|
| JUCE 8 (8.0.15) | AGPLv3, **or** a commercial JUCE licence | Under AGPLv3: anyone who gets a build gets the full source under AGPLv3. Under a commercial licence: nothing about SECTOR-9's own source. |
| Steinberg ASIO SDK (standalone app only) | GPLv3, **or** Steinberg's proprietary ASIO licence agreement | Under GPLv3: the app's source under a GPLv3-compatible licence (AGPLv3 is). Closed source needs Steinberg's agreement, or a standalone built without ASIO. |
| Steinberg VST3 SDK (through JUCE) | MIT (since VST 3.8, 2025; checked in this tree) | Keep the licence text. Already done in the package. |
| CLAP, clap-helpers, clap-juce-extensions | MIT | Keep the licence texts. Done. |
| Fonts Chakra Petch, VT323 | SIL OFL 1.1 | Keep the licence texts; don't sell the fonts alone. Done. |
| Microsoft C++ runtime (linked in) | Visual Studio runtime terms | Allowed in your own programs. |

**One thing to settle on any path.** Two E-mu tables were copied from emu3bm, which is GPL: the 128
envelope times (`DiskImage.cpp`, `envTime`) and the 128-step pan table (`DiskImage.cpp`, `panPercent`;
the Python reader's copy is already a formula, `emu_reader.pan_percent`, giving all 128 values exactly). THIRD-PARTY.txt currently says no code from those projects is in SECTOR-9. They are values
of the hardware's own behaviour, which may not be protected at all, but rather than rely on that:
- the pan table is a straight line (64 steps left, 63 right, floored) and can be computed instead of
  copied, in the plugin as already in the Python reader (left for after v0.3.0, so the plugin binary
  stays the one being checked in Ableton);
- the time table can be replaced by values from E-mu's own documentation or a measurement, or kept with
  the THIRD-PARTY wording corrected and emu3bm's licence honoured (fine on the AGPLv3 path below, if
  emu3bm is GPLv3 or "v2 or later"; a GPLv2-only licence could not be combined with AGPLv3).

## The options

### A. Keep it private (now)

Nothing to do. You can use it yourself; you can't give the build to anyone.

### B. Open source under the AGPLv3: free, the simplest way to share

- Cost: none. JUCE's AGPLv3 option covers it; ASIO's GPLv3 combines with AGPLv3; MIT and OFL parts are fine.
- Duty: whoever gets a build can get the complete source (a public repository does it), under AGPLv3.
- You may still charge for builds, but anyone may pass the source and builds on, free.
- Before publishing the repository: the real commercial disks are not in it (they stay outside the repo,
  in the session scratchpad); the test fixtures are synthetic; the git history shows each commit's author
  name and email, which become public.

### C. Closed source (sold or free): a JUCE licence and an ASIO decision

- JUCE: **Starter** (free) while your revenue or funding from using JUCE, donations included, stays at or
  under $20,000 a year; **Indie** ($800 perpetual or $40 a month) up to $300,000; **Pro** ($3,500 or
  $175 a month) above that. Check the current JUCE EULA before buying: the figures here are from JUCE's
  published tiers, as reported on its forum.
- ASIO: sign Steinberg's ASIO licence agreement (proprietary path), or ship the standalone app without
  ASIO (it would still have the Windows audio drivers; the VST3 and CLAP plugins don't use ASIO at all).
- The two emu3bm tables above must be replaced (closed source can't include GPL material).

### D. Both: AGPLv3 source plus paid convenience

Publish under B and sell signed builds, support or extras. Common for open audio tools; the licence
still lets anyone build and share it for free.

## Hosting, once the licence is chosen

- B or D: a public Git repository (GitHub, Codeberg or GitLab) with the zips as release assets.
- C, free: a page with the zip (your own site, itch.io, KVR's product listing).
- C, paid: a shop that handles VAT (Gumroad, itch.io, Paddle and the like).
- On any path: the sampler makers' names (Akai, E-mu, Kurzweil, Roland, Ensoniq) describe which disks it
  reads, which is fine; don't use their logos or suggest endorsement.

## Recommendation

To share it without spending money: **B**. Fix the two emu3bm tables (or confirm emu3bm's licence version),
add a LICENSE file, publish the repository, then tag and upload v0.3.0. To sell it closed: **C** with JUCE
Starter until revenue passes $20,000, a standalone without ASIO (or Steinberg's agreement), and the two
tables replaced.

## Sources

- JUCE 8 EULA amendments and tiers: https://forum.juce.com/t/amendments-to-the-juce-end-user-licence-agreement-for-juce-8/61265
- JUCE tier revenue limits: https://forum.juce.com/t/revenue-limits-for-juce-tiers/61058
- VST 3 licence (MIT): https://steinbergmedia.github.io/vst3_dev_portal/pages/VST+3+Licensing/VST3+License
- Steinberg's VST 3.8 / ASIO announcement: https://www.soundonsound.com/news/steinberg-adopt-mit-license-vst3
- VST3 MIT and ASIO GPLv3 explained: https://librearts.org/2025/11/steinberg-relicenses-vst3-and-asio/
