# Audit, round 14

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round14` (after the round 13 fixes); all 60 ctest entries passed. "Run" means a probe of mine
(`tests/probe.cpp`, target added at the end of the copy's `CMakeLists.txt`; it includes `arrange_test.cpp` for its
helpers: commands, synthetic clicks, offline engine, sandboxed HOME in `tmp/home`). "Test" means a test of the project.
"Code" means reading only. Line numbers are those of the copy, under `src/ui/`.

## Part A. Round 13 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 ripple cut with a locked event | met | Test. Run: also with a group that has a locked member (not run last round): the pasted events keep their takes. |
| D2 take swap keeps what the event holds | **partly** | Test for notes, names and layer removal. Run: the colour of the event is lost (D4). |
| D3 kept comp comes back with its fades | met | Test. |
| D4 nothing over a locked event | met | Test. Run: a swept comp also goes around it. |
| D5 loop set by hand stays | met | Test. |
| D6 the group stays on a swap | met | Test. |
| D7 M4A brought back | met | Test (where `ffmpeg` is installed). |
| D8 the whole layer row answers | met | Test. |
| F37 several automation points | **partly** | Test. Run: the selection outlives Deselect and a hidden lane, and Delete then removes those points (D1); after undo it is half kept (D3). Escape in a group drag restores the points. |
| F38 marker copy, cut, paste | met | Test. Run: copy and paste (pasting at the same place stacks two markers). |
| F39 events dragged to the browser | **partly** | Test. Run: reversed, muted, looped, disabled-track and looped MIDI files are written; odd names and equal names give distinct files; an unwritable folder is reported. Redo after the drop moves the events (D2). |
| U37 point menu | met | Test. |
| U38 double-click deletes a note | met | Run: also right after a move; one undo brings it back. |
| U39 velocity dragged on the note | **partly** | Run: clamps at 1 and 127, comes back, one undo step. Escape does not cancel it (D5). |

### Defects, worst first

**D1. Delete removes automation points that were deselected or are not on screen.** Run: box two points. (a) Ctrl+D
(Deselect), Delete: both points go; they stay highlighted after Ctrl+D. (b) Hide the lane (A), Delete: both points go,
with the lane invisible. (c) Select a marker, Delete, Delete again: the marker goes, then the points.
`edit.selectNone` (`arrange/commands.cpp:202`) does not clear `s->points`; nothing clears it when a lane is hidden
(`:671`); only a press elsewhere on the canvas does (`arrange/canvas.cpp:644`).
Acceptance: Deselect, hiding the lane and selecting something else drop the point selection; Delete never removes a
point that is not shown.

**D2. Redo after dropping events on the browser moves them.** Run: event at beat 0, drag it out over a folder of the
Files tab: the file is written and the event is at 0; `canRedo` is true; Ctrl+Shift+Z puts the event at beat 18, where the
pointer left the arrangement. The drop cancels the gesture with `finish(true)` (`arrange/canvas.cpp:1074`), which calls
`doc->undo()` (`:591`) and so leaves the abandoned move on the redo stack. Escape during a drag does the same (run:
`canRedo` true afterwards).
Acceptance: after a cancelled or dropped-outside drag there is nothing of it to redo.

**D3. Undo of a group move leaves half the selection.** Run, grid 1 beat: points at 2, 3, 9; box 2 and 3; drag one beat
right; Ctrl+Z: only the point at 3 is still selected (it matches the new time of the other one), and Delete removes that
one alone. `arrange/state.h:77` keeps points by time and says they "match no more" after an undo.
Acceptance: after undo the same points are selected, or none.

**D4. "Next take in its place" loses the event colour.** Run: give a comped event a colour, Next take, Previous take: the
colour is gone and no layer has it. `bare` ignores `color` when it decides whether a layer already holds the event
(`arrange/ops.cpp:1680`), so it is not kept in one, and the event that takes its place does not inherit it.
Acceptance: the event that takes the place keeps the colour, as it keeps the group.

**D5 (minor). Escape does not cancel a drag in the note editor.** Run: Alt+Ctrl drag on a note up 20 px, Escape, drag on,
release: velocity 80 becomes 110. A note move is the same. `editors/note_view.cpp` has no `keyPressEvent` (the
arrangement has one).
Acceptance: Escape during a note or velocity drag restores the notes.

**D6 (minor, not from round 13). Shift+M is the key of both "Mute events" and "Metronome settings".** Code:
`arrange/commands.cpp` (`event.mute`) and `shell/main_window.cpp:483`; `syncActions` gives a doubled key to the first id
(`:631-636`), so the metronome window has a listed key that does nothing. Run only as far as both commands carrying
Shift+M.
Acceptance: the two have different default keys.

## Part B. New differences

### Functional

#### F40. With several events selected, one of them cannot be adjusted alone
**Reference.** Dragging volume or a fade on one selected event changes all of them; holding Alt changes only that one and
keeps the selection. MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm
**OpenStudio.** Run: two events selected, Alt drag on the gain handle of one: both get gain 1.679, as with a plain drag
(`ids_` is the whole selection, `arrange/canvas.cpp:680`; used by the fade and gain drags, `:876-906`).
**Impact.** Balancing phrases after selecting a row of them means deselecting first and selecting again.
**Acceptance.** Alt held on a gain, fade or fade-curve drag changes only the grabbed event.

#### F41. No range selection from transient to transient
**Reference.** Shift+Tab creates a range up to the next transient, and widens it each time; Ctrl+Backspace goes to the
previous transient and Shift+Ctrl+Backspace shortens the range. MANUAL/Editing_Topics/Transient_Detection_and.htm
**OpenStudio.** Run (command list) and code: the only transient commands are detect, slice, add bend markers, next and
previous (`arrange/commands.cpp:501`). Shift+Tab goes to the previous transient and selects nothing
(`arrange/canvas.cpp:1225`).
**Impact.** Cutting out a breath, a word or a drum hit means placing both range edges by hand.
**Acceptance.** Shift+Tab extends a range on the selected tracks to the next transient; a second command shortens it;
"previous transient" gets another key.

#### F42. The mix cannot be exported without the effects on Main
**Reference.** "Bypass Master Effects" in the export dialog renders without the inserts of the main output, meant for
limiters and compressors used to imitate mastering. MANUAL/Mixing_Topics/Mixing_Down.htm
**OpenStudio.** Run: the dialog's boxes are Mono, Dither, Match loudness and "Bring the mix into the session"
(`shell/dialogs.cpp:525-600`, nothing about the Main inserts).
**Impact.** Sending a mix to mastering means switching the Main inserts off, exporting, and remembering to switch them on.
**Acceptance.** A box in Export mix renders without the Main inserts and leaves the session as it was.

### UI

#### U40. The waveform in the audio editor cannot be magnified
**Reference.** Dragging the level scale beside the waveform zooms its amplitude, for quiet audio; there is a Data Zoom
control too. MANUAL/Editing_Topics/Edit_View_Event_Editing.htm
**OpenStudio.** Code: the drawn height is gain times samples, with no view factor (`editors/audio_view.cpp:224-236`);
wheel, ruler and zoom commands change only the time scale (`:175`, `:283`, `:314-317`). Search for "data zoom",
"waveZoom", "ampZoom", "amplitude" in `ui/`: nothing.
**Impact.** Breaths, tails, noise and quiet takes are a flat line when editing them.
**Acceptance.** A vertical zoom of the waveform in the audio editor that changes only the drawing.

#### U41. The count-in does not say how many beats are left
**Reference.** During precount the Record button shows the beats remaining. MANUAL/Recording_Topics/Activating_Recording.htm
**OpenStudio.** Code: the engine publishes only a yes or no (`engine/core/engine.cpp:872`, `countingIn`), and the time
display writes the fixed word "count-in" (`shell/bars.cpp:142`).
**Impact.** A player with a two-bar count, away from the screen's detail or with the click low, comes in by guesswork.
**Acceptance.** While counting in, the Record button or the time display shows the beats left, down to 1.

#### U42. No macro toolbar
**Reference.** A toolbar of buttons that run macros or commands, in groups and pages, shown per view (arrangement, note
editor, audio editor). MANUAL/Editing_Topics/Macro_Toolbar.htm
**OpenStudio.** Code: macros exist (`shell/dialogs.cpp:252-330`) but run only from Tools > Macros
(`shell/main_window.cpp:606-610`), the editor dialog or an assigned key. No toolbar holds them.
**Impact.** Repetitive editing chains are two menu levels away or need a key to be remembered.
**Acceptance.** A toolbar that can be shown, with one button per macro (groups and pages can wait).

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Tested: "several automation points selected, moved and deleted together" | Deleted also when deselected or hidden (D1, D3). |
| Tested: "events saved as WAV or MIDI files" | Leaves a redo that moves them (D2). |
| Tested: "other takes in place" | Loses the event colour (D4). |
| Missing | Lacks: Alt for one event of a selection (F40), range by transients (F41), export without Main effects (F42), waveform zoom (U40), count-in countdown (U41), macro toolbar (U42). |

The Tested and Missing tables were not checked line by line against the tests.

## Not checked
A sound card or a visible window; VST3; MIDI hardware; a real system drag onto the browser (a stand-in gave the folder).
Point drags on lanes in seconds, on pan, send and effect lanes, on stepped shapes and during playback with automation
writing (code read only, same drag routine). Export of stretched events, audio parts and frozen tracks' files; the level
inside the exported files. Drum view and several open parts for double-click and velocity. Markers across tempo changes.
F41, U40, U41 and U42 are absences shown by the command list or by reading; U40 to U42 were not run.

## Outcome (2026-12-27)

The six defects and the six differences were checked in the code; the manual pages were not opened a second time. All are
done and tested (`testRound14` in `tests/arrange_test.cpp`, run as `arrange_test round14`), without a sound card.

| Item | What was done |
|---|---|
| D1 | Deselect, hiding the lane or the track, and selecting an event, a range or a marker let go of the selected points. |
| D2 | A drag that is given up (Escape, or dropped on the browser) leaves nothing to redo. |
| D3 | After an undo no point is selected. |
| D4 | A colour given to the event stays in the place; a colour that came with its take goes with the take. |
| D5 | Escape gives up a drag in the note editor, and drawing gain or moving a bend marker in the audio editor (this last one is not tested). |
| D6 | "Metronome settings" is on Ctrl+Shift+M. A test now fails if two global commands share a default key. |
| F40 | Alt while dragging gain, a fade or its curve changes only the event under the hand. Tested with gain. |
| F41 | Shift+Tab makes or widens a range up to the next transient, Ctrl+Shift+Backspace shortens it, Ctrl+Backspace goes to the previous transient. Shift+Tab no longer goes back. |
| F42 | "Without the effects on Main" in both export dialogs; for stems only when they are rendered as soloed. Not tested with stems. |
| U40 | A slider under the waveform and Alt+wheel: up to 36 dB, only the drawing. |
| U41 | The beats left are shown in the time display, large, down to 1. The Record button itself does not show them. |
| U42 | View > Macro bar: one button per macro. No groups, no pages, no other commands, the same bar in every view. |
