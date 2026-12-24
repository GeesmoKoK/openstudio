# Audit, round 4

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen snapshot of 2026-12-22 after the round 3 fixes, built in a scratch directory; all 43 ctest entries passed. "Run"
means a probe of mine in that copy (synthetic events and direct calls, offscreen, sandboxed HOME). "Test" means a test
of the project. "Code" means reading only. Line numbers are those of the snapshot.

## Part A. Round 3 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 undo and Escape keep written automation | met | `doc.cpp:43-69`, `canvas.cpp:56-64`. Test (`testRound3`: move, Escape, pass starting mid-drag). |
| D2 a timer splits the drag | **partly** | Timers close only their own gesture (`doc.h:24`; test for the inspector, code for mixer and MIDI). A controller still cancels a drag that has not moved yet (run, E3 below). |
| D3 template from a frozen track | met | `session.cpp:45-51`. Test. |
| D4 step input stuck after hiding | met | `editors.cpp:105`, `60`, `143`. Test. |
| D5 undo moves the step cursor back | met | `editors.cpp:97-104`. Test. Side effect, E4. |
| D6 dot in export name; "+ Insert" on VCA; Alt with Range; template `.live` | met | Tests (`testRound3`); VCA also run. |
| D6 preset replaced without asking | met | `plugin_editor.cpp:410-411`, `mixer.cpp:956` (code, no test). |
| D6 damaged preset file overwritten | met | `plugin_editor.cpp` `storePresetLibrary`. Test (`mixer_editors_test.cpp`). |
| F4 VST3 presets (the part left open in round 3) | **partly** | A "Presets" submenu exists (`mixer.cpp:940-961`, code, no test). Choosing again the preset already loaded, after turning knobs in the plug-in window, does nothing: the session's `stateBase64` is unchanged until captured, so the edit is empty and the engine keeps the live instance (`build.cpp:276`). Code only, no VST3 window here. |
| F7 metronome settings | met | Run: level, "only while recording" and an own sample all change the rendered click. Right click on the button opens it (`bars.cpp:245`). The project test only checks the stored values. |
| F8 versions | **partly** | Save, list with dates and restore work (test). The restore dialog can write one session into another (E1), and Save as loses the list (E5). |
| F9 shared parts | **partly** | Commands, mark and separation work (test; `.tram` and `.song` round trips keep the link, run). Moving shared parts silently unlinks them (E2). |
| U7 range in the upper half | met | `canvas.cpp:466-477`, `986-992`. Test. |
| U8 tools on right click | met | `canvas.cpp:1008`, `1012`. Test. |
| U9 step input toolbar | met | `editors.cpp:42-53`. Test and screenshot (step length, Back, Rest). |

### Defects, worst first

**E1. "Restore version" can overwrite another session.** The dialog is modeless, built once and reused
(`main_window.cpp:443-447`, list filled once in `dialogs.cpp:653`), and `restoreVersion` (`session.cpp:89`) keeps the
`name` and `root` of whatever is open. Run: open the dialog on session A, open session B, choose Restore version again:
the same dialog still lists A's versions; Restore puts A's tracks into `b.tram`. A later Save replaces B on disk, and
A's relative media paths are resolved in B's folder.
Acceptance: opening or creating a session closes the dialog (or refills it); a version of another session is never
applied.

**E2. Moving shared parts unlinks them.** `copyRange` and `copyClips` separate by default (`ops.cpp:444`, `463`) and are
used for moves as well as copies (`canvas.cpp:809`; `commands.cpp:175-176`, `569`, `582`). Run, with two linked parts:
- dragging a range over one of them to bar 5: the moved part is independent, without any message;
- "Move section to cursor": the moved part is independent;
- cut both and paste: neither is linked to the other any more.

With the arrow selecting ranges (U7) the first is an everyday gesture. A split or Insert time also makes the right-hand
piece independent (`ops.cpp:254`).
Acceptance: a move (range drag, section move, cut and paste) keeps the content shared; only independent copies unlink.

**E3. A controller cancels a drag that has just been pressed.** Between the press and the first mouse move the document
has no open gesture, so `midi_links.cpp:95` takes the `edit` branch and `canvas.cpp:63` drops the drag. Run: press on a
part, one linked CC arrives, drag 4 bars: the part stays at 0. The same drag without the CC moves it.
Acceptance: a linked control moved while the mouse button is down never cancels the gesture.

**E4. Step cursor jumps back to a deleted note.** `followHistory` (`editors.cpp:97-104`) places the cursor at the first
recorded step whose notes are gone, whatever removed them. Run: enter three notes, delete the first by hand, rename the
track, Ctrl+Z, play a key: the note lands at 0.00, under the start of the part.
Acceptance: only undoing or redoing a step's own notes moves the cursor.

**E5. Save as under a new name empties the version list.** Versions are looked up by the current file name
(`session.cpp:66`). Run: save a version, Save as `a2.tram`: 0 versions. They stay on disk under `Versions/a/`, with no
way to reach them from the program.
Acceptance: Save as carries the versions, or "Restore version" can still reach them.

**E6. Smaller.** The metronome dialog is modeless and never refreshes, so it shows old values after undo, after the
count-in button or after another session is opened (code, `dialogs.cpp:676`).

## Part B. New differences

### Functional

#### F10. Imported loops do not follow the session tempo
**Reference.** Loops carry a file tempo (from the file, its name, the Inspector or detection) and are stretched to the
session tempo when the track is in Timestretch; a new session can make that the default.
MANUAL/Editing_Topics/Timestretching.htm, MANUAL/The_Browser_Topics/Files_Tab.htm
**OpenStudio.** Import places the file at its own speed (`state.cpp:209-254`); no source tempo is stored or editable.
"Stretch audio" (`inspector.cpp:184`) only rescales when the tempo is edited afterwards (`ops.cpp:552-560`).
**Impact.** A 100 bpm drum loop dropped into a 120 bpm song drifts from the second beat and has to be stretched by hand,
one event at a time.
**Acceptance.** An audio file has an editable tempo (prefilled from the file name); on a track set to stretch, importing
`x_100bpm.wav` into a 120 bpm session gives an event 100/120 as long, on the grid.

#### F11. An armed track with monitoring off shows no input level
**Reference.** A record-enabled track's meter moves with live input and has a clip indicator for the input.
MANUAL/Recording_Topics/Audio_Tracks.htm
**OpenStudio.** Input only reaches the track when it is monitored (`engine/core/process.cpp:299-300`). Run, input at
0.5: monitor Auto peak 0.5, monitor Off peak 0.0. The arrange meter has no clip hold either (`tracklist.cpp:183-189`).
**Impact.** Anyone monitoring through the interface cannot check level or clipping before a take.
**Acceptance.** Armed with monitoring off, the track and channel meters show the input peak without sending it to the
outputs; a clip mark stays until clicked.

#### F12. No "Return to start on stop" switch: it is always on
**Reference.** It is an option (Transport menu, transport bar right click, Alt+Num 0); with it off, playback resumes
where it stopped. MANUAL/Editing_Topics/Common_Editing_Actions.htm
**OpenStudio.** Stop keeps the cursor at the start point and Play seeks to it (`commands.cpp:76-83`). Only Pause
(Shift+Space) continues from the stop point.
**Impact.** Listening through a song in stretches with Space replays the same passage every time.
**Acceptance.** A remembered switch; off, Stop leaves the cursor at the playhead; on, today's behaviour.

### UI

#### U10. The edge between two adjacent events cannot be dragged as one
**Reference.** Near the bottom of the junction, the arrow sizes both events at once so no gap appears.
MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm
**OpenStudio.** A press picks one event and one edge (`canvas.cpp:419-452`, `585`).
**Impact.** Moving an edit point after a split (the usual comping and speech edit) takes two drags and lining them up.
**Acceptance.** At the bottom of a junction a two-headed cursor appears; dragging moves the end of one and the start of
the other together, one undo step.

#### U11. Dragging an event below the last track does not create one
**Reference.** Dragged to where no track exists, a new track of the same type is created.
MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm
**OpenStudio.** Outside the existing tracks the vertical offset is discarded (`canvas.cpp:690-691`). Only files and
effects from the browser create tracks.
**Impact.** Moving a phrase to its own track means adding the track first.
**Acceptance.** Dropping in the empty area under the tracks makes a track of the right type holding the event, one undo
step.

#### U12. Tracks cannot be hidden in the arrangement
**Reference.** The Track List shows and hides tracks, and can be linked to the console's channel list.
MANUAL/Mixing_Topics/The_Console.htm
**OpenStudio.** "Hide channel" sets `extra.mixerHidden`, read only by the console (`mixer.cpp:314`, `797`, `1162`). The
arrangement skips a `hidden` flag (`view.cpp:122`) that no command or control sets.
**Impact.** In a large session finished or reference tracks cannot be put out of the way, short of folding them into a
folder.
**Acceptance.** A track list with a show/hide mark per track, hide in the track menu, and "show all"; hidden tracks
still play.

Seen and not written up: no drag handle at an event's corner to loop it (only "Loop content" in the menu and inspector,
MANUAL/Editing_Topics/Common_Editing_Actions.htm); no zoom toggle or zoom history (MANUAL/Editing_Topics/Navigating_With_Zoom.htm);
no Follow Chords or track notes (MANUAL/Editing_Topics/Track_and_Event_Inspectors.htm).

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Tested: Recording "metronome level and 'only while recording'" | No test hears the click: `testRound3` checks the stored values, and no engine test sets `clickGain` or `clickDuringRecordOnly`. The behaviour works (run). |
| Tested: Editors "step input ... step length" | No test changes the step length (`stepLength` appears in no test); only the visibility of the bar is checked. |
| Untested | Lacks presets of VST3 from the channel menu explicitly (only "presets of VST3 plug-ins") and replacing a preset with the same name. |
| Missing | Lacks file tempo / loop conform, input level on unmonitored armed tracks, return-to-start switch, sizing two adjacent events, new track by dragging an event, hiding tracks in the arrangement. |

## Not checked
Real sound card, MIDI controller and VST3 window (so F4 is from code); the VST3 preset menu was not exercised; touch
timing; anything in a visible window; recording into a shared part with real input.

## Outcome
Every claim was checked against the code and is true. E1-E6, F4 (reload of the same preset), F10-F12 and U10-U12 are fixed;
tests: `testRound4` in `tests/arrange_test.cpp`, `core_tests.cpp` (input level, clip mark, metronome levels),
`mixer_editors_test.cpp` (step length, step cursor). F4 has no test: it needs a VST3 plug-in.
Decided otherwise: splitting a shared part, by hand or with Insert time, still makes the right-hand piece independent. If
both halves stayed linked, transposing one would transpose the other. Moves keep the link.
Found while fixing: the clip mark of every meter came from a peak that was never reset, so clicking it away did nothing.
