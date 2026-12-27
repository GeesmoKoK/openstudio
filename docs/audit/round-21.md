# Audit, round 21

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round21`, build `build-audit`; 66 of 66 ctest entries passed (without `rtmidi`).
"Run" means a probe of mine: `tests/probe.cpp` (engine alone; null audio driver and a fake MIDI driver for the clock) or
`testProbe21` at the end of this copy's `tests/arrange_test.cpp` (`arrange_test p21`, offscreen window). "Test" means the
copy's own tests; "Code" means reading only. Line numbers are those of the copy. Levels are peaks of the built-in synth.

## Part A. Round 20 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 sends before the fader and solo | Met | Test, not probed further |
| D2 cue mixes and solo | Met | Test, not probed further (the stated limits stand) |
| D3 clock round a loop | Met | Run, 4 s each: loop of 0.37 s 192 of 192 clocks; loop of 5 ms (shorter than a block) 192; start 3 ms before the loop end 192; 0.37 s at speed 1.5 288 of 288. One start and one stop each |
| D4 key and metre changes in the score | Met | Test, Code |
| D5 every pass of a looped part | Partly | Run: all passes are written, but a note written into a later pass is lost from sight and hearing: D2 |
| D6 time code off a frame, D7 start off a sixteenth | Met | Test, Code |
| D8 solo on a VCA, D9 stored drum map, D10 dim bump | Met | Test |
| F58 chase of long notes | Partly | Test for play and loop. Notes are left sounding: D1, D3, D4 |
| F59 loop start, end, shift | Met | Test, Code |
| F60 count-in notes | Partly | Test. Overdub: D5. Sustain pedal: D6 |
| U58 file menu in the browser | Partly | Test. Run: linked folder, D7 |
| U59 fader in the inspector | Met | Test. A small mismatch: D10 |
| U60 follow modes | Partly | Test. Run: D8 |

### Defects, worst first

**D1. Deleting or muting the only notes of a track while they sound leaves them sounding.**
Run: one note of 8 s, playing; reload the session without it, or with its part muted: peak 0.133 still there 12 s later
(with another note left anywhere on the track: 0.000). Only Stop ends it. `engine/core/process.cpp:411` skips the whole
MIDI block, release included, when `nd.midi` is empty.
Acceptance: a note that no longer exists is released at once, also when nothing else is left on the track.

**D2. A note drawn into a later pass of a looped part is never heard; in the score it cannot even be seen.**
Run: a part of one bar (4 beats) looped to four. Pencil in the score in bar 3: the source gets a note at beat 10.25, the
note fields say "1 note, 3.3.2.00", and the score shows nothing new. Pencil in the note editor in bar 3: a note at beat 9,
drawn solid in bar 3 only. Both lie past the loop length, so the engine drops them (`engine/core/build.cpp:515`,
`score.cpp:70`). The writing places are `score.cpp:418` and `note_view.cpp:351` and `:463` (the last two: the first run,
the others Code).
Acceptance: what is written in any pass goes to the same place of the source and sounds in every pass.

**D3. A note sounding when replace recording starts hangs until Stop.**
Run: armed instrument track, record mode Replace (also Touch replace), note from 0 to 1 s, Record pressed while it sounds:
still 0.133 four seconds later. With Overdub: 0.000. `process.cpp:410-411` stops processing the part, so its release is
never sent.
Acceptance: what the part started is released when replacing begins.

**D4. Changing the track's input "Transpose" during playback hangs the sounding note.**
Run: note of 8 s, `midiTranspose` set to 3 while it sounds: 0.133 still there 12 s later. The release is transposed by the
new amount (`process.cpp:387`), so it names another pitch. (The inspector box "Transpose" of the track writes that field.)
Acceptance: a note is released at the pitch it was started with.

**D5. Overdub with "Keep notes played during the count-in" makes a second part over the one being overdubbed.**
Run: part from beat 8 to 12, record mode Overdub, record from 8 with one bar of count-in, one note during the count-in and
one later. Switch off: one part, both notes of the take in it (the count-in one dropped). Switch on: the old part stays and
a new part from 4 to 12, with both new notes, lies on top of it. The guard only looks for events that begin before the
downbeat (`arrange/state.cpp:976-977`); the part to overdub into is then not found, as the take now starts before it.
Acceptance: overdubbing into an existing part never creates an overlapping one.

**D6. A sustain pedal put down during the count-in is lost.**
Run: pedal down in the count-in, a note after the downbeat, pedal up: the take's only controller event is the release
(CC 64 = 0). The pedal-down is erased with everything before the take (`engine/core/record.cpp:93`; only notes are carried
over). The notes that should ring on play short. Also Code for pre-roll and punch.
Acceptance: controllers held at the downbeat (at least the pedal) are written at the start of the take.

**D7. Renaming in the browser can take a used file away when the session reaches it through a linked folder.**
Run: session file `p/link/a.wav`, `link` a symbolic link to `p/real`. Rename `p/real/a.wav` to `b` in the Files tab: no
second name is kept, and the session's path no longer exists. `usedIn` compares `absoluteFilePath`
(`shell/browser.cpp:342`); the same test guards Trash and folders (Code).
Acceptance: files are compared by their canonical paths.

**D8. With the playhead in the middle or at the left, dragging in the ruler or global tracks during playback drifts.**
Run: marker at beat 62 dragged 10 px (0.25 beat). Stopped: 62.25. While following, with 8 beats played before the move:
70.25. Only `canvas->dragging()` holds the view still (`arrange/view.cpp:116`), not a drag in `GlobalLanes` (markers,
sections, loop range, tempo; the others Code).
Acceptance: the view does not scroll while the ruler or a global track is being dragged.

**D9. Switching MIDI clock on or off during playback sends no start or stop.** (low)
Run: switched on while playing: clocks arrive, no song position, no "continue", so a sequencer that follows stays put.
Switched off while playing, then Stop: no "stop", so it is left running (`process.cpp:664`, `:670`).
Acceptance: switching on sends position and "continue" at the next sixteenth; switching off sends "stop".

**D10. The inspector's Volume box stops at 6 dB while the fader beside it goes to 10.** (low)
Run: channel at +9 dB, the box reads "6,0 dB" (`shell/inspector.cpp:214`; `mixer/controls.h:35`).
Acceptance: box and fader have the same range.

## Part B. New differences

The manual pages were read through a fetch tool that returns a condensed text.

### Functional

#### F61. No range selection in the audio editor
**Reference.** MANUAL/Editing_Topics/Edit_View_Event_Editing.htm: the arrange view's tools work in the Audio Editor too,
Paint excepted. MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm: the Range tool selects an area inside events, which can
then be moved, split at its borders or deleted.
**OpenStudio.** Code: the editor's tools are Select, Draw, Erase, Split, Mute, Line (`editors/session.h:13`), and
`editors/audio_view.cpp:269-312` only handles split, gain drawing and bend markers: a drag with the arrow selects nothing.
Not run.
**Impact.** Cutting a breath or a click out of a take, the reason to open the editor, takes two splits and a delete.
**Acceptance.** Drag with the arrow or a range tool in the audio editor marks a time range; Delete, split at range, mute
and gain act on it, one undo step each.

#### F62. No "Extract to tempo track"
**Reference.** MANUAL/Editing_Topics/Timestretching.htm: from an audio event's menu, the timing of a performance is written
into the song's tempo map, so that the song follows what was played.
**OpenStudio.** Code: "Detect the tempo of the file" stores one figure for the file (`arrange/state.cpp:205-219`); searched
`extract` (only chords) and tempo map writing from transients in `src/ui/arrange`. A bar line can be dragged to fit, one at
a time.
**Impact.** A band recorded without a click has to be mapped bar by bar.
**Acceptance.** On a selected audio event, a command writes one tempo per bar (or beat) from its transients; the audio does
not move; one undo step.

#### F63. A send cannot be copied to another channel by dragging
**Reference.** MANUAL/Mixing_Topics/Effects_Signal_Routing.htm: a send is dragged onto another channel's send rack to copy
it (Alt moves it); dragging the rack's header copies all of them.
**OpenStudio.** Code: the only drag that starts in the console carries an insert (`mixer/mixer.cpp:954`, `dropInsert`);
`Strip::dropped` (`:906-910`) accepts plug-ins only. Copying channel settings replaces more than the sends.
**Impact.** Giving eight vocal channels the same reverb and delay sends is done by hand, level by level.
**Acceptance.** Drag a send row onto another strip: same target, level, pan and pre/post; one undo step.

### UI

#### U61. No K-System scales on the Main meter
**Reference.** MANUAL/Mixing_Topics/Metering.htm: the right-click menu of an output meter offers K-20, K-14 and K-12.
**OpenStudio.** Code: the meter menu has Peak, RMS, LUFS and pre-fader (`mixer/mixer.cpp:1245-1261`); searched `K-14`,
`ksys` in `src` and `engine`, nothing.
**Impact.** Those who mix to a K scale cannot read their level against it.
**Acceptance.** Three entries for Main: the scale's zero at -20, -14 or -12 dBFS, average and peak shown, kept between runs.

#### U62. The peak hold cannot be set up
**Reference.** MANUAL/Mixing_Topics/Metering.htm: the right-click menu of any meter sets peak hold and how long it holds,
for all channels.
**OpenStudio.** Code: the hold line of a console meter only rises until the meter is clicked (`mixer/controls.cpp:338`,
`:345`); searched `holdLength`, `peak hold` in `src/ui`, nothing.
**Impact.** After one loud hit the mark says nothing about the present level until each channel is clicked.
**Acceptance.** Menu: hold off, a few seconds, or until clicked; applies to all meters and is remembered.

#### U63. The ruler has no samples or frames
**Reference.** MANUAL/Editing_Topics/The_Grid.htm: the timebase can be Seconds, Samples, Bars or Frames, for the grid and
for snapping.
**OpenStudio.** Code: a single switch "Ruler in seconds" (`arrange/commands.cpp:220`, `arrange/globals.cpp:80-94`); no frame
or sample ruler, although a frame rate is chosen for time code.
**Impact.** Work to picture or to a time-code list cannot be read in frames.
**Acceptance.** Ruler and position display offer timecode (at the chosen frame rate) and samples.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Arrange: "long notes that sound when playback starts in them" | Notes can hang (D1, D3, D4) |
| Arrange: "files renamed, filed and put in the trash" | Not safe through linked folders (D7) |
| Arrange: "following the playhead ... in the middle or at the left" | Ruler drags drift (D8) |
| Editors: "cut, copy and paste of notes (also into looped parts)", "every pass of a looped part" | Drawing into a later pass gives a silent note (D2) |
| Recording: "all notes of the count-in" | Overlapping part in overdub (D5), pedal lost (D6) |
| Hardware control: "MIDI clock ... sent to a port" | No start or stop when switched during play (D9) |
| Missing | Add range selection in the audio editor, extract to tempo track, dragging sends, K-System, peak hold settings, timecode and samples rulers until built |

## Not checked
- Real audio and MIDI devices, VST3 plug-ins, a visible window, a physical clock receiver.
- Solo fixes beyond the copy's tests; stems and export with solo.
- Chase: drums, frozen tracks, MIDI sends, range export, the cost on very long parts.
- Count-in with punch, pre-roll, several armed tracks, layers, quantize while recording.
- Score: flats, two staves, PDF, narrow windows. Browser: unwritable folders, odd names. Inspector fader: automation,
  groups, undo or selection change during a drag, VCA, Main, folders.
- Adding the probe targets re-ran CMake, after which RtMidi's own build ran its hot-plug check by itself (virtual ALSA
  ports; no sound).

## Outcome (2026-12-27)

The ten defects and the six differences were checked in the code; the manual pages were not opened a second time. All are
done and tested (`testRound21` in `tests/arrange_test.cpp`, run as `arrange_test round21`), without a sound card or MIDI
devices. The tests of the ten defects were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | A track whose notes are gone, or muted, still lets go of the ones it had started. |
| D2 | In the note, drum and score editors, and in step input, a note written into a later pass goes to its place in the content. |
| D3 | What the part was playing ends where the replacing take begins. |
| D4 | A release goes to the key and channel its note was sent to, for played notes too. |
| D5 | Overdubbing into an event leaves out the notes of the count-in, and says so. |
| D6 | Controllers that are not at zero when the take opens are written at its start. |
| D7 | Files are compared by where they really are, whatever link they are seen through. |
| D8 | The view waits while something is dragged in the ruler or the global tracks. |
| D9 | Switched on: position, "continue" and clocks. Switched off: stop. |
| D10 | The box goes to 10 dB, like the fader. |
| F61 | Drag with the arrow. Del deletes; right button: delete, split at the ends, mute, 1 dB louder or quieter. The gain goes into the gain envelope, so the event is not cut. A reversed event cannot be cut. |
| F62 | "Tempo track from the audio", per bar or per beat. The first clear attack of the event counts as the start of a bar and goes on the nearest bar line. Tested with one synthetic performance that slows down evenly, not with real music. A track that stretches its audio is set to "Follow". |
| F63 | Drag a send up or down out of its row and onto another channel; Alt moves it. Along the row still sets the level. Dragging the header to copy all of them is not done. |
| U61 | K-20, K-14 and K-12 in the menu of the Main meter; average as the bar, peak as the line. |
| U62 | No hold, 2 s, 5 s or until clicked, in the menu of any console meter; the meter of the transport follows it. The figure under a meter still keeps the highest peak until clicked. |
| U63 | "Ruler" in the View menu: bars, seconds, time code, samples. The clock shows the same and takes it when typed. The grid and snapping stay in bars and beats. |
