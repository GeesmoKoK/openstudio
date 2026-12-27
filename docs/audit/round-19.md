# Audit, round 19

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round19`, build `build-audit`; 65 of 65 ctest entries passed.
"Run" means a probe of mine (`tests/probe.cpp`: `probe`, `probe 2`, `probe 3`; offscreen, it calls `ops::` functions,
commands or widgets, not a visible window); "Test" means the copy's own tests cover it; "Code" means reading only.
Line numbers are those of the copy. Positions are in quarter notes (qn).

Left out on purpose, already known and being fixed: the SF2 reader trusting the indices of a damaged file, and names shown
as rich text in the plug-in window.

## Part A. Round 18 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 default preset in MIDI import and built-in templates | Met | Test |
| D2 width of the row of inserts | Met | Test |
| D3, D4 linked folders, unreadable files | Met | Test |
| D5 focus after changing insert | Met | Test |
| F52 sounds in sampler and pads | Partly | Run: SF2, then WAV, then nothing and back; loading while playing; engine at 96 kHz (same pitch); freeze and unfreeze; disable and enable; duplicate track; save into another folder and reopen; restore a version; move the WAVs and locate them; eight kinds of damaged `samples` data (no crash, a new load works); empty and junk .wav, .sf2, .sfz are refused; `.song` and DAWproject say the sampler is left out. A missing pad sound: D1. Not run: export from the dialog, bounce, A/B and presets, stereo files, MP3 and other compressed files, a moved .sf2 or .sfz |
| F53 painting drum hits | Partly | Run: triplets, snap off, Escape (nothing left), past the end of the part (it grows), Line tool, one undo step. Part that starts off the grid: D3. Code: places already taken are skipped |
| F54 stored drum maps | Partly | Test. Run: choosing a stored map again adds another copy (D4) |
| U52 group in the inspector | Met | Test. Code: the form is rebuilt when a group is added, renamed or removed |
| U53 key command files | Met | Test. Code: damaged files are refused; keys of commands that do not exist here are dropped without a word |
| U54 pinned sessions | Partly | Test for the pins themselves. Many pins: D2 |

### Defects, worst first

**D1. A drum pad whose file is gone plays the built-in sound, and its window still shows the file's name.**
Run: load a WAV on pad 1, save, delete the copy in `Media`, open in a new window: the pad's note plays the synthetic
kick (peak 0.66; the file gave 0.18), the label reads "Pad 1: mine". The status bar says once "sound cannot be read",
and the file counts as missing. `engine/core/build.cpp:306` hands the pad an empty path, which restores the built-in
sound (`engine/dsp/src/sampler.cpp:155`); `plugin_editor.cpp:648-655` shows the pool name without looking at the
file. Code: a render uses the same loader, so the mix would carry that other kick (not run).
Acceptance: a pad with a missing sound is silent (as a missing audio event is) and its window says the file is missing.

**D2. Many pinned sessions make the main window taller than the screen, also while working in the arrangement.**
Run: with 0, 5 and 10 pins the main window's minimum height is 659 px; with 20 pins it is 969 px, and a window asked to
be 1280 x 720 comes out 969 high. The start page has no scroll area (`dialogs.cpp:96-141`) and sits in the same stack as
the workspace (`main_window.cpp:137-141`), so its height counts even when it is not shown.
Acceptance: with 20 pins and more the window's minimum height does not grow; the list scrolls.

**D3. Painting from the first cell of a part that starts off the grid puts every hit off the grid.**
Run: a part at qn 0.3, grid 1/16, snap on, pencil drag from 0.4 to 1.4: hits at 0.3, 0.55, 0.8, 1.05, 1.3. The same drag
begun at 0.6 gives 0.5, 0.75, 1, 1.25. `note_view.cpp:344` holds the first hit at the start of the source, and the case
`Hits` counts all further steps from that note.
Acceptance: apart from a first hit held at the start of the part, painted hits lie on grid lines.

**D4. Every choice of a stored drum map adds another copy of it to the session.**
Run: choose "Stored: R&B kit" three times: `drumMaps` has three entries and the menu lists "R&B kit" three times. Two
tracks given the same stored map get two separate maps, so a renamed row changes on one only. `note_view.cpp:623-626`.
(Code: the menu texts are not escaped, so Qt takes the "&" as a mnemonic mark.)
Acceptance: choosing a stored map that the session already holds unchanged selects that one; "&" is shown.

## Part B. New differences

### Functional

#### F55. No MIDI clock or MIDI time code can be sent to hardware
**Reference.** MANUAL/Setup_Topics/Set_Up_Your_MIDI_Devices.htm: for an external instrument one can switch on sending
MIDI Clock, MIDI Clock Start and MIDI Time Code, for devices with their own sequencer or tempo-bound LFOs.
**OpenStudio.** Code: the engine has it all (`setMidiClock`, `engine/core/engine.cpp:334`; clock, start, stop, song
position and MTC in `engine/core/process.cpp:633-690`), but nothing in `src/` sends that command (searched
`setMidiClock`, `midiClock`, `MIDI clock`, `mtc`). Not in PARITY.md.
**Impact.** Drum machines, arpeggiators and synced delays outside the computer cannot follow the song.
**Acceptance.** In Options: a MIDI output port (from `IMidiDriver::listPorts`), "Send MIDI clock" and "Send MIDI time
code" with frame rate; kept between runs and applied at start.

#### F56. "Dim solo" does nothing
**Reference.** MANUAL/Mixing_Topics/The_Console.htm: Dim Solo lowers the channels that are not soloed by a chosen amount
(-6 to -24 dB) instead of muting them.
**OpenStudio.** Run: two tracks of equal level on Main: both 0.40, one soloed 0.20, then `mixer.solo.dim` on: still
0.20. The button and Shift+D only store `extra.mixer.dimSolo` (`mixer.cpp:785`, `:824`, `:1254`); no engine code reads
it (searched `dimSolo`, `globalDim`, `dim` in `engine/core`). docs/SPEC.md lists "dim solo"; PARITY.md does not.
**Impact.** A button that claims to keep the rest audible while one part is checked, and mutes it all the same.
**Acceptance.** With it on, a solo leaves the other channels audible at the chosen level (default -12 dB); exports and
stems are not affected.

#### F57. Buttons of a controller cannot run commands (play, stop, record, macros)
**Reference.** MANUAL/Editing_Topics/Macro_Toolbar.htm: macros and other commands can be assigned to buttons of a MIDI
device, also of one without native support that sends MIDI CC.
**OpenStudio.** Code: a MIDI link can only drive volume, pan, mute, send level or an effect parameter
(`midi_links.cpp:48-53`, `midi_links.h`); nothing there runs a command, and no MMC or control-surface code exists
(searched `mackie`, `MMC`, `controlSurface`, `ctx->run` in `midi_links.cpp`). Not in PARITY.md.
**Impact.** Someone recording alone has to reach for the computer to start, stop or redo a take.
**Acceptance.** In the key commands dialog, "Learn MIDI" for the selected command (CC or note); pressing the control
runs it once per press; kept between sessions.

### UI

#### U55. A track cannot be given one MIDI keyboard or channel as its input
**Reference.** MANUAL/Recording_Topics/Instrument_Tracks.htm: the input of an instrument track is chosen among the
defined keyboards (or All Inputs) in the Add Tracks menu and the I/O selector of the track column or inspector.
**OpenStudio.** Run: the choices of an instrument track are "None" and "All MIDI inputs" (`state.cpp:252`; the console
menu too, `mixer.cpp:1108`). The engine already filters by device and channel (`engine/core/build.cpp:209-210`,
`process.cpp:435-436`). Not in PARITY.md.
**Impact.** With a keyboard and a pad controller, every armed track records both.
**Acceptance.** The input lists each MIDI input port, with "all channels" or one channel; saved with the session; a
port that is not there stays chosen and is shown as absent.

#### U56. Nothing shows that MIDI is arriving
**Reference.** Same page: the meter of an instrument track moves with the note data from its keyboard.
**OpenStudio.** Code: the engine reports `MidiActivity` (`engine/core/engine.cpp:676`; seen in a run), but only MIDI
linking and step input read it (`midi_links.cpp:78`, `editors.cpp:74`); meters show audio only. So a MIDI track, a
sampler without a sound or an unarmed track shows no sign of the keyboard.
**Impact.** When nothing sounds one cannot tell a dead cable from a wrong instrument.
**Acceptance.** Incoming notes show on the track (meter or light) according to velocity, or a MIDI light in the
transport.

#### U57. The score cannot be printed or saved as PDF
**Reference.** MANUAL/Score_Editor_Topics/Score_Editor_toolbar.htm: a printer button (and Session/Print Score) prints the
score; a PDF comes from the system's print dialog.
**OpenStudio.** Code: the score view has no such control and `score.cpp` no print or export code (searched `print`,
`pdf`, `export`, `QPageSize`, `addAction`, `QToolButton`); Qt PrintSupport is not linked. Not in PARITY.md.
**Impact.** A written part cannot be handed to a player.
**Acceptance.** "Save as PDF..." in the score view: the whole part on A4 or Letter pages with its name, breaking between
bars (`QPdfWriter` is in QtGui, no new module).

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Files: "recent sessions pinned to the top" | With many pins the window outgrows the screen (D2) |
| Editors: "drum hits painted by dragging" | Off the grid from the first cell of an off-grid part (D3) |
| Editors: "drum maps kept for other songs" | A copy per choice (D4) |
| (no line) | Dim solo has a button and does nothing, and is in none of the three lists (F56) |
| Missing | Add MIDI clock and time code output, commands on controller buttons, MIDI input per device and channel, MIDI activity, score printing until built |

## Not checked
- Real audio and MIDI devices, VST3 plug-ins, a visible window, a printer.
- Export through the dialog with sampler sounds; stereo and compressed samples; A/B and presets with a sound; replacing
  the instrument.
- Group selector with several tracks selected, folders and VCAs; narrow and renamed inserts in the row; unreadable and
  linked files beyond the copy's tests.
- Audio and pitch editor, macro controls, tempo detection, loop tools, video: no difference from them is reported.
- Manual pages were read on 2026-12-27 through a fetch tool that returns a condensed text, not the raw page.

## Outcome (2026-12-27)

The four defects and the six differences were checked in the code; the manual pages were not opened a second time. All are
done and tested (`testRound19` in `tests/arrange_test.cpp`, run as `arrange_test round19`), without a sound card or MIDI
devices. The tests of the four defects were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | A pad whose file cannot be read is silent, and the window says "(file missing)". It plays again when the file is back. |
| D2 | The start page scrolls; 30 pins do not change the least height of the window. |
| D3 | Only a first hit held at the start of the part is off the grid; the others are on its lines. |
| D4 | A stored map that the song has unchanged is used, not copied; "&" is shown in the menu. |
| F55 | "MIDI" in the options: port, clock, time code and its rate (24, 25 or 30). |
| F56 | Works, at -12 dB or, with the right button, -6, -18 or -24. A channel that goes through a bus is turned down once. Exports are not affected. |
| F57 | "Learn MIDI" and "Clear MIDI" in the key commands, for a controller or a note. Not while a dialog waits for an answer. The note is still played by armed tracks. |
| U55 | Each port, the computer keyboard and one channel or all, in the inspector, the track column and the console. A port that is not there is shown as not connected. |
| U56 | A light in the transport, brighter with more velocity; its tooltip has the last message. Not a meter on each track. |
| U57 | "PDF..." in the score editor: A4 or Letter, with title and page numbers. Not sent to a printer. While at it, the clefs after the first line are no longer filled in. |

The change also carries the solo state over an edit, which could make a small step in the sound of a track heard only as a sidechain key (read, not tested).
