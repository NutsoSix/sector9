# First load in a host: checklist

The tests run the engine and the interface without a host. This checks what only a host shows: scanning,
the editor in a real window, transport, automation, saving the project, several instances. About 15 minutes.
Note anything that differs from "you should see" and send it back (the report section at the end).

Build and install in one step: close the DAW, open PowerShell as administrator, and from the repo run

```
powershell -ExecutionPolicy Bypass -File tools\install.ps1
```

It builds the VST3 and CLAP plugins (Release) and replaces them in `C:\Program Files\Common Files\VST3\`
and `...\CLAP\`, then says which commit it installed. Rescan plugins in the DAW afterwards. (`-NoBuild`
installs the last build; `-NoClap` the VST3 only.) It also installs the standalone app to
`%LOCALAPPDATA%\Programs\SECTOR-9\SECTOR-9.exe` with a SECTOR-9 shortcut in the Start menu (`-NoStandalone`
leaves it out; close a running SECTOR-9 first). Its audio settings (OPTIONS > Audio/MIDI Settings) list ASIO
drivers next to the Windows ones.

Disks to use: `out/fixtures/akai_hd.iso` (an Akai hard disk with programs) and `out/fixtures/roland_cd.iso`
(a Roland S-7xx CD with a performance), made by `tools/make_fixtures.py`. A real disk of your own is better
still for steps 3-5.

Already checked without a DAW (`Sector9HostTest`, see the README): the built VST3 scanned and loaded through
JUCE's VST3 hosting; sound at 44.1-192 kHz with blocks of 16-4096 samples, whole and uneven; its saved state
read into a second copy saves and sounds the same; the editor opened and closed during playback; SECTOR-9's
220 parameters automated from another thread; bypass; copies loaded and freed. Not checked that way: any
DAW's own behaviour, CLAP, and the window inside a DAW.

Known from that test, not understood: the test program sometimes doesn't finish exiting (Windows can't end
it for many minutes and it keeps SECTOR-9.vst3 open). It looks like a thread waiting in a driver, not
SECTOR-9's code, but if your DAW stays in Task Manager after you quit it with SECTOR-9 in a project, say so.

## 1. pluginval (5 min, no DAW)

pluginval is Tracktion's free plugin validator (github.com/Tracktion/pluginval, releases page). Run:

```
pluginval.exe --strictness-level 5 --validate "C:\Program Files\Common Files\VST3\SECTOR-9.vst3"
```

You should see: `SUCCESS` at the end. If it fails, send the last 40 lines of its output.

## 2. Scan and open

- Rescan plugins; SECTOR-9 appears as an instrument (vendor Sector9).
- Put it on an instrument track and open its window.

You should see: the ENGINE page, crisp at the window's size; resizing the window scales the interface.

## 3. Pads

- Drag `akai_hd.iso` onto the plugin window. The status line says it is mounted; LIBRARY lists its folders.
- In LIBRARY pick a folder, click LOAD FOLDER -> PADS 1-16.
- Play MIDI notes C1 to D#2 (36-51) from a keyboard or a MIDI clip.

You should see: each note plays one pad, the pad lights up, the VOICES count at the bottom moves. Playing
with the transport running and stopped both work. No clicks at note starts beyond what the sample has.

## 4. A program on the keys

- In LIBRARY select a program (the Akai kit, P:A/LIVE/KIT) and click LOAD PROGRAM -> KEYS.
- Play across the keyboard; open LAYERS, drag a zone, play again; click UNDO.

You should see: the mode switches to KEYS; the zones on LAYERS play where they are drawn; the drag is
heard at once and UNDO puts it back.

## 5. A Roland performance

- Drag `roland_cd.iso` in; in LIBRARY, folder "Performances / CMB", select CMB:Split and click LOAD PROGRAM -> KEYS.
- On channel 1 play C1 (kit) and C4 (nothing: the strings are on channel 2).
- On LAYERS click PARTS: OWN CHANNEL so it reads PARTS: ANY CHANNEL; play C4 on channel 1 again.

You should see: the strings sound on channel 1 only after the switch.

## 6. Automation and MIDI learn

- Automate MACRO 1 (in the host's parameter list as "Macro 1") with a ramp over two bars. On MOD set slot 1
  source MACRO 1, destination PITCH +/-12 ST or CUTOFF +/-4 OCT, some amount; play a held note through the ramp.
- On MOD set a slot's source to the LFO, its rate to 1/4 instead of HZ, and play with the transport running
  at two tempos.

You should see: the knob follows the automation on screen and the sound follows it; the synced LFO
follows the host's tempo.

## 7. Save and reopen the project

- With pads loaded, a program with an edited zone, a slice on a pad (CHOP), and PARTS: ANY CHANNEL set:
  save the project, close the host, open the project again.

You should see: everything as it was: pad names (slices keep their numbers, "... S02"), the edited zone, the
setting. Then rename the disk image's folder and reopen: pads show as missing ("MISSING: ..." in the pad's
waveform on ENGINE), and LOCATE FOLDER... (pointing at the renamed folder) brings them back with their names.
The program on the keys comes back too, with its edited zone.

## 8. Several instances, outputs, sample rates

- Add a second instance on another track with a different disk; play both.
- On OUTPUTS send a pad to output 2; in the host enable the plugin's second output.
- Switch the host's sample rate (44.1 and 48 kHz, 96 kHz if you can) and buffer size (64 and 1024).

You should see: the instances don't affect each other; the pad comes out of output 2; pitch and speed are
the same at every rate and buffer size.

## 9. Offline render

- Bounce/export a few bars that use pads and a program.

You should see: the render sounds the same as playback.

## Report

For each step: OK, or what happened instead (with the host's name and version, the plugin format, and a
screenshot if it's visual). Crashes: the host's crash log or the last thing done before it.
