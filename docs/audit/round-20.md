# Audit, round 20

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round20`, build `build-audit`; 65 of 65 ctest entries passed (run without `rtmidi_alsahotplug`, which
makes ALSA ports).
"Run" means a probe of mine (`tests/probe.cpp`: the engine alone, constant inputs or clips; `tests/probe2.cpp`: null audio
driver and a fake MIDI driver; `tests/probe3.cpp`: offscreen window, score PDF rendered and looked at); "Test" means the
copy's own tests cover it; "Code" means reading only. Line numbers are those of the copy. Levels are linear; the test input
is 0.4. Positions are in quarter notes (qn).

## Part A. Round 19 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 pad with a missing file | Met | Test. Code: the silent pad is kept across a prepare and the file is tried again on each rebuild; freeze and export load the same way |
| D2 start page scrolls | Met | Test. Templates and recovery entries not run |
| D3 painted hits off grid | Met | Test, Code |
| D4 stored drum maps | Partly | Test. A copy is still added after a row was muted: D9 |
| F55 MIDI clock and time code | Partly | Run: straight play is exact (480 clocks in 10 s at 120 bpm). Loop, start off a sixteenth, time code started off a frame: D3, D6, D7. Code: a port that is absent is looked for again, with a new RtMidi client, at every message (`rt_midi_driver.cpp`, `out()`) |
| F56 dim solo | Partly | Run: bus in bus, folder, hardware output and a channel through a bus are turned down once; solo and dim switched while playing give no step. Code: export erases `dimSolo`; freeze and bounce render an isolated track; AFL and PFL do not count as solo. D1, D2, D8, D10 |
| F57 commands on controller buttons | Met | Test, Code: several events in one poll, deleted macro (does nothing), commands that open windows are queued, one control per command, unknown stored commands are harmless, learning ends with the dialog. A control that is also linked to a parameter does both, without a word |
| U55 one port and channel as input | Met | Test, Code (engine filter, inspector, track column, console, several selected tracks). An armed track set to another port ignores the computer keyboard, as chosen |
| U56 MIDI light | Met | Test, Code |
| U57 score as PDF | Partly | Run. Key and metre changes, looped parts: D4, D5 |
| Damaged SF2 files | Met | Run: 100,000 files with damaged `pdta` words against `tsf.h` with a guard page behind every block; 44,772 loaded and played, no fault |

### Defects, worst first

**D1. A send before the fader of a channel that solo cuts is still heard, also in exported stems.**
Run: A and B both send to the effects channel R, A before the fader (pre fader or pre inserts). Solo B: A reaches Main at
full level (0.400; with its send after the fader, 0.000). "Export stems, as when soloed" of B: peak -4.4 dB, where B
alone with its send is -14.0 dB, so A is in B's stem. It also depends on what was soloed before: after soloing a track
that A keys and then B, A is silent (0.000). `engine/core/process.cpp:881` leaves the gain of a muted channel "as it
was" (1 for one that was heard, and in a fresh render), and the fader mute does not reach sends taken before it (`:212`).
Acceptance: what a solo cuts does not reach a shared return or a stem through a send before the fader, whatever was
soloed earlier.

**D2. Soloing a channel cuts the performer's cue mix.**
Run: A sends before the fader to a cue mix on outputs 3-4. Solo B, which does not send to it: the cue goes from 0.400 to
0.000 (0.100 with dim solo). With B also on the cue and dim solo on, A falls from 0.400 to 0.100 in the headphones. A
cue channel is treated like any other (`process.cpp:867-869`, only Main, Monitor and VCA are left out).
Acceptance: solo in the console, muted or dimmed, leaves the level of every cue mix as it was.

**D3. A MIDI clock receiver falls behind on every pass of a loop.**
Run: loop of one beat for 10 s: 465 clocks where 480 are due (20 passes); without the loop, 480. No song position is sent
at the wrap. At the wrap the ticks between the last block start and the loop end, or between the loop start and the next
block, are dropped (`process.cpp:652-659`).
Acceptance: over 20 passes the number of clocks matches the time played within one tick.

**D4. The score does not show a key change inside a line, nor a metre change at the start of a line.**
Run: key C, then G from qn 4, F# on every beat: bars 2 to 6 (same line) have no key signature and no accidental, so they
read as F natural. 4/4, then 3/4 from the seventh bar (first of line two): "3/4" is printed nowhere. `score.cpp:221` draws
only the key at the head of a line while accidentals follow the key of each bar; `score.cpp:255` skips the metre when
`k == i`. Same on screen.
Acceptance: every change of key and of metre is printed where it happens, also at a line break.

**D5. The PDF of a looped part has only the first pass; the rest is rests.**
Run: a part of one bar looped to four: bar 1 has the notes, bars 2 to 4 whole-bar rests. `engrave` (`score.cpp:65-72`)
reads each note of the source once; the note editor and the engine repeat them.
Acceptance: the score shows what plays in every pass.

**D6. MIDI time code is wrong when playback starts between two frame boundaries.**
Run at 30 fps from 10.0583 s: the codes received read 10:01, 10:03 ... 10:13, **10:31**, 10:17; 8 of 37 are not two
frames after the one before. From a frame boundary all are right. The eight quarter frames are each computed from their
own time and may start at any quarter (`process.cpp:666-668`).
Acceptance: all eight pieces describe one frame and piece 0 falls on a frame boundary, from any start position.

**D7. Starting off a sixteenth leaves the receiver offset for the whole play.**
Run: play from qn 1.1: song position 4 (qn 1.000) is sent with "continue". Code: the first clock is due at qn 1.125, so the
receiver takes it for the clock after qn 1.0, an eighth of a quarter note (62 ms at 120 bpm) late from there on
(`process.cpp:644-649`). Stop in place and play again is enough with snap off.
Acceptance: song position, "continue" and the first clock agree on one sixteenth (send the next one, and start there).

**D8. Solo on a VCA channel silences the channels it controls.**
Run: A assigned to VCA V, solo V: A and every other channel 0.000 (all dimmed to 0.100 with dim solo). The VCA strip has
an S button, and the engine does not carry its solo to the members (`process.cpp:886`).
Acceptance: solo on a VCA solos its members.

**D9. A stored drum map is copied again after a row of it was muted.** (low)
Code: muting and unmuting leaves `"mute": false` on the entry (`note_view.cpp`, "Mute row"), the stored map has no such
key ("Store map..." erases it), so the comparison at `note_view.cpp:629` fails and a second map of the same name is added.
Acceptance: the mute flags are left out of the comparison.

**D10. Switching Dim solo on while a solo is active makes a short bump.** (low)
Run: the unsoloed channel goes from silence to 0.100 but peaks at 0.213 on the way: its fader opens while the route gain
is still coming down from 1 (`process.cpp:882`).
Acceptance: the peak does not pass the level it ends at.

## Part B. New differences

### Functional

#### F58. A note that started before the play position is not heard
**Reference.** MANUAL/Setup_Topics/Advanced_Options.htm: "Chase Long Notes" plays notes that began earlier than the
playback position as if they began there.
**OpenStudio.** Run: built-in synth, one note of 4 s; play from 0: peak 0.167; play from 2 s: 0.000. The engine seeks its
MIDI cursor to the first event at or after the position (`process.cpp`, "discontinuity: binary search"); searched `chase`
in `engine/` and `src/`, nothing. Not in PARITY.md.
**Impact.** Playing from the middle of a verse, held pads, strings and bass notes are missing until the next note.
**Acceptance.** On play, seek and loop wrap, notes that span the position sound (a switch in Options); controllers need
not be chased.

#### F59. No "Set loop start / end" at the cursor and no "Shift loop"
**Reference.** MANUAL/Recording_Topics/Loop_Recording_on_Audio_Tracks.htm: Set Loop Start and Set Loop End put the locators
at the cursor; Shift Loop and Shift Loop Backwards move the loop by its own length to the next or previous stretch.
**OpenStudio.** Code: the loop commands are on/off, loop the selection, follow the selection and go to start or end
(`arrange/commands.cpp:135-145`); searched `setLoopStart`, `shiftLoop`, `loop.shift`. The ends can be typed in the
transport, which is not a key press. Not in PARITY.md.
**Impact.** Marking a passage by ear while it plays, or stepping through a song eight bars at a time, needs the mouse.
**Acceptance.** Four commands, assignable to keys and controller buttons; each one undo step.

#### F60. Notes played during the count-in are thrown away, even if still held on the downbeat
**Reference.** MANUAL/Setup_Topics/Advanced_Options.htm: "Reveal Precount Notes" keeps the MIDI notes played during the
count-in.
**OpenStudio.** Run: record with a one-bar count-in; a key pressed during the count-in and released after recording had
started is missing from the recording altogether (only the later note is there). Capture begins when the transport rolls
(`process.cpp:443`). Not in PARITY.md (retrospective recording is another thing).
**Impact.** A first note played a little early is lost, and the take has to be redone.
**Acceptance.** A note still down on the downbeat is recorded from the start; a switch also keeps the earlier ones.

### UI

#### U58. Files in the browser cannot be renamed, deleted or filed from there
**Reference.** MANUAL/The_Browser_Topics/Files_Tab.htm: the right-click menu of a file or folder has New Folder, Show in
Explorer/Finder, Rename, Delete (to the trash), Import to Pool and Set as Root / Up.
**OpenStudio.** Code: the file tree has no context menu (`shell/browser.cpp:156`; the only `setContextMenuPolicy` calls
there are for instruments and effects, `:102`, and the pool, `:245`). Not in PARITY.md (its pool line is about the pool).
**Impact.** Sorting out takes and samples means leaving the program.
**Acceptance.** Right-click in the Files tab: new folder, rename, move to trash (asks first), show in folder, import to
pool.

#### U59. The inspector has no channel fader or level meter
**Reference.** MANUAL/Editing_Topics/Track_and_Event_Inspectors.htm: a "Show Channel Fader" button adds the selected
channel's fader, inserts and sends to the inspector.
**OpenStudio.** Code: inserts and sends are there, but the level is a number box ("Volume", `shell/inspector.cpp:179`);
searched `fader`, `meter` in that file, nothing. Not in PARITY.md.
**Impact.** With the console closed, the selected channel's level cannot be seen or ridden.
**Acceptance.** A switch in the inspector shows the fader with its meter and clip mark for the selected channel.

#### U60. Only one way of scrolling with the playhead
**Reference.** MANUAL/Editing_Topics/Common_Editing_Actions.htm: autoscroll (F) has the modes Turn Over, Continuous Center
and Continuous Left.
**OpenStudio.** Code: follow is on or off, and on means turning the page when the playhead passes 90 % of the width
(`arrange/view.cpp:115-119`); searched `continuous`, `followMode`. Not in PARITY.md.
**Impact.** While editing during playback the view jumps a whole screen; a fixed playhead cannot be had.
**Acceptance.** The three modes, chosen from the menu of the follow command, kept between runs.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Mixer: "the others turned down instead of muted while one is soloed" | Cue mixes are turned down too (D2); sends before the fader, D1 |
| Hardware control: "MIDI clock and time code sent to a port" | Wrong on loops, off-grid starts and off-frame time code (D3, D6, D7); only straight play from the start is right |
| Editors: "a score saved as PDF" | Missing key and metre changes (D4), looped parts (D5) |
| Editors: "drum maps kept for other songs" | A copy after muting a row (D9) |
| (no line) | DAWproject export drops track inputs and, unlike `.song`, says nothing (Code: `dawproject.cpp` never reads `input`) |
| Missing | Add chasing of long notes, loop start/end/shift commands, count-in notes, file operations in the browser, inspector fader, autoscroll modes until built |

## Not checked
- Real audio and MIDI devices, VST3 plug-ins, a visible window, a printer, a physical clock receiver.
- MIDI clock: seek while playing with a real disk delay, tempo changes and pulling the port out were only read.
- Score PDF: two staves, percussion clef, very dense bars, long names, one-bar and empty parts were not looked at.
- Locating a missing pad file and editing while drums play; templates and recovery entries on the start page.
- Macro controls, tempo detection, video, keyboard accessibility: no difference from them is reported.
- Manual pages were read on 2026-12-27 through a fetch tool that returns a condensed text, not the raw page.
- Adding my probe targets re-ran CMake's configure step, after which RtMidi's own build ran its hot-plug check once by
  itself (it uses virtual ALSA ports).

## Outcome (2026-12-27)

The ten defects and the six differences were checked in the code; the manual pages were not opened a second time. All are
done and tested (`testRound20` in `tests/arrange_test.cpp`, run as `arrange_test round20`), without a sound card or MIDI
devices. The tests of the ten defects were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | What solo cuts is also cut in its sends before the fader, from the first sample of an export on. |
| D2 | Solo, muted or dimmed, leaves cue channels and the sends to them alone. A send to a cue after the fader, and the effects return of a channel that is cut, are still silenced: both take the signal after the solo. |
| D3 | The count of clocks goes on round the loop: 191 of 191 in 4 s of a loop of one beat. |
| D4 | A change of key has its signs where it happens, with naturals for those that end; a new metre is printed at the head of the line. |
| D5 | Every pass of a looped part is written, on screen too. |
| D6 | The eight pieces tell the frame on which the first was sent, on a frame boundary. |
| D7 | Position, "continue" and the first clock are those of the next sixteenth. |
| D8 | Solo on a VCA solos its channels, also through another VCA. One without channels silences nothing. |
| D9 | Muted rows do not count when a stored map is looked for in the song. |
| D10 | No bump: a channel that was silent starts at the level it ends at. |
| F58 | On, with a switch in the options ("MIDI"). Notes held at the end of a loop are released there. Controllers are not chased. |
| F59 | "Set loop start", "Set loop end", "Shift loop back", "Shift loop forward" in the Transport menu, without a key of their own. The place is the exact one, not the grid. |
| F60 | A key still down counts from the downbeat; so does one held into a punch. Options: "Keep notes played during the count-in", which makes the part start earlier; not when replacing, nor where there is an event already. A key still down at the end of a take is kept as well. |
| U58 | Right button in Files and in its search results: new folder, rename, move to the trash, show in folder, import to the pool, open as the top folder, go up. A folder with files of the open session is left alone. |
| U59 | "Show the fader" in the inspector, with meter and clip mark. Grouped channels and automation follow it as in the console. |
| U60 | Turn the page, playhead in the middle or at the left, in the Transport menu and the options. |

Part C: a DAWproject export now says that track inputs are not written, and a missing clock port is looked for once a
second instead of at every message.
