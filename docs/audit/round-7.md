# Audit, round 7

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen snapshot of 2026-12-24 after the round 6 fixes, built in a scratch directory; all 45 ctest entries passed
(`arrange_test round6` among them). "Run" means a probe of mine in that copy (direct calls, commands, offscreen renders,
sandboxed HOME). "Test" means a test of the project. "Code" means reading only. Line numbers are those of the snapshot,
under `src/` unless said otherwise.

## Part A. Round 6 fixes

| Item | Verdict | Evidence |
|---|---|---|
| R1 stretched sound on time | met | Test. Run: looped stretched event on time within 6 ms; 5 to 80 ms events keep their level; live playback through `processBlock`, also after a seek, has the same attacks as the offline render plus the same constant delay (about 21 ms) for stretched and plain material. Far outside the tested speeds attacks are early, see Part C. |
| R2 crossfade with a part | met | Test. Run: part trimmed, with a fade, with a gain, two parts, and dissolve after X: all equal to the loose events. |
| R3 envelopes and fades follow the tempo | met | Test. Run: a part and its loose events render the same after a tempo change. Frozen content does not follow, see D1. |
| R4 merge keeps what is heard | met | Test. Run: transposed, velocity-scaled and shared parts merged, render identical. |
| R5 recording into a transposed part | met | Test. |
| R6 no input on a frozen track | **not met** | Fixed in the track list only, see D2 (run). |
| R7 hidden events not selected | met | Test. |
| R8 commands in the menus | met | Test. Run: Event menu lists each once. |
| F16 note cut, copy, paste | partly | Test for the basic case. Paste into a looped part is wrong, D3 (run). |
| F17 stems tick list, markers | partly | Test. Solo makes silent files, D4 (run). |
| F18 import from another session | met | Test. Run: imported twice, no duplicate ids, three times the level, saved, read back, two undos. Frozen tracks with another tempo: D1 (code). |
| U16 event colour | met | Test. Run: kept by split and by merging into a part. |
| U17 Ctrl+wheel | met | Test. |
| U18 marker buttons | met | Test. |
| Files at another sample rate | met | Test (44.1 kHz file). |
| Transients not before the attack | met | Test (Q as heard). |

### Defects, worst first

**D1. A tempo change or Insert time leaves the contents of a frozen track behind; unfreezing puts events on the wrong
bar.** Run: audio event at bar 3 (beat 8), freeze, set the tempo from 120 to 60, unfreeze: the event is at beat 4.
Run: same event, insert 4 beats at the start: the frozen rendering moves to beat 12, unfreeze puts the event back at
beat 8. `retimeImpl` (`ui/arrange/ops.cpp:680`) walks only `t["clips"]`, not `extra.frozen.clips` or its lanes (the
saved originals, `ui/arrange/state.cpp:514-528`). Code: import from a session with another tempo goes through the same
function, and Remove time and arranger section moves are likely affected.
Acceptance: after a tempo change, insert or remove time, unfreeze gives the events where they would be had the track
not been frozen (or the edit is refused with a message).

**D2. The inspector still offers audio inputs on a frozen instrument track.** Run: freeze an instrument track, select it:
the Input box is empty and lists "Input 1-2"; choosing it and unfreezing leaves an instrument track with a hardware audio
input, so it no longer takes MIDI. This is R6. `ui/shell/inspector.cpp:171-172` has no frozen check (a frozen track has
kind AUDIO).
Acceptance: no input box on a frozen track.

**D3. Notes pasted into a later pass of a looped part are never heard.** Run: part of 16 beats looping a 4-beat
content, one note; copy it, cursor at beat 6, paste: the note is stored at beat 6 of the 4-beat content, and the part
plays notes only at 0, 4, 8, 12. `ui/editors/editors.cpp:329-346` does not fold the cursor into the loop.
Acceptance: the pasted note is heard at the cursor (beat 6, and in every other pass at the same place).

**D4. With a track soloed, the stems of the other ticked tracks are silent.** Run: two audio tracks, solo the first,
export both: the second file has peak 0, no warning. The reference describes each stem as that channel soloed
(MANUAL/Saving,%20Import%20and%20Export/Export_Stems_from_your_Session.htm), so the session's solo should not matter.
Acceptance: every ticked, unmuted track has its sound whatever is soloed.

## Part B. New differences

### Functional

#### F19. Stems leave out send effects and bus processing
**Reference.** Each stem equals the channel soloed in the console and heard.
MANUAL/Saving,%20Import%20and%20Export/Export_Stems_from_your_Session.htm
**OpenStudio.** A stem is the channel's own post-fader signal (`engine/core/render.cpp:117`). Run: a track sending at
unity to a bus: mix RMS 0.57, track stem 0.28, bus stem 0.28.
**Impact.** A vocal sent to reverb arrives dry; the receiver must add the return files by hand. (The present way does add
up to the mix, so keep it as an option.)
**Acceptance.** An option makes a track stem contain what soloing it plays, returns included.

#### F20. Dragging a file onto an event does not replace its audio
**Reference.** Dragging a file or clip from the browser onto events with Alt replaces their audio; with Alt+Ctrl all
events using the same clip. MANUAL/Fundamentals_Topics/Drag_and_Drop.htm
**OpenStudio.** `ArrangeView::dropData` (`ui/arrange/view.cpp:214`) gets no modifiers and always adds new events.
**Impact.** Swapping a drum sample or a corrected take means delete, drop, and redo trim, fades and gain.
**Acceptance.** Alt-drop on an event keeps its place, length, fades and gain and plays the new file.

#### F21. A track cannot be duplicated without its events
**Reference.** "Duplicate" copies the track and its settings; "Duplicate (complete)" also the events.
MANUAL/Arranging_Topics/Duplicating_Tracks.htm
**OpenStudio.** Only one command, which copies the events too (`ui/arrange/commands.cpp:476`; run).
**Impact.** A second take or a double with the same inserts and sends needs the events deleted afterwards.
**Acceptance.** Both commands exist; the plain one gives the same settings and no events.

### UI

#### U19. Inserts cannot be dragged from one channel to another
**Reference.** An effect on a track is dragged onto another track to copy it with its settings.
MANUAL/Fundamentals_Topics/Drag_and_Drop.htm
**OpenStudio.** Channels accept drops from the browser only (`ui/mixer/mixer.cpp:859-862`), and no widget of the mixer or
inspector starts a drag (code: no `QDrag` under `src/ui`). Copy and paste of inserts exist as commands.
**Impact.** The usual gesture does nothing.
**Acceptance.** Dragging an insert slot onto another strip adds a copy with the same parameters.

#### U20. The Pool menu lacks rename, show in folder and delete file
**Reference.** A clip's context menu in the Pool renames the file, shows it in the file manager and deletes it, among
others. MANUAL/The_Browser_Topics/Pool_Tab.htm
**OpenStudio.** The menu has "Select the events that use it" and "Locate file..." (`ui/shell/browser.cpp:171`).
**Impact.** Recordings keep automatic names, and finding or removing one means leaving the program.
**Acceptance.** Rename (events keep playing), Show in folder, and Delete file with a confirmation.

#### U21. Freeze has no options
**Reference.** Freezing asks whether to keep the original state and how long the tail is (automatic with a maximum, or
fixed). MANUAL/Editing_Topics/Track_Freeze.htm
**OpenStudio.** Freezes at once with a 2 s tail (`ui/arrange/state.cpp:514`, code).
**Impact.** A long reverb or delay is cut off in the frozen track.
**Acceptance.** The tail length can be chosen, and a 5 s reverb is whole with a 6 s tail.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Untested: "attacks may sound up to 5 ms early (8 ms when slowed down or pitched down a lot, 14 ms with WSOLA)" | Holds near the tested speeds only. Run, first sample above 10 % of an 0.8 hit: at 50 % speed 17-20 ms early (WSOLA 24-28), at 25 % 56-68 ms, with a peak of 0.59 in the 30 ms before the hit; -24 st 36-67 ms. Say the range that was measured. |
| Tested: "freeze" | No test of tempo or time edits with a frozen track (D1). |
| Tested: "input selector on the track" | The inspector box is wrong on frozen tracks (D2). |
| Tested: "cut, copy and paste of notes" | Not for looped parts (D3). |
| Tested: "one file for each ticked track or channel" | Silent files when something is soloed (D4). |
| Missing | Lacks: send effects in stems; replacing an event's audio by dragging; duplicate track without events; dragging inserts between channels; Pool rename, show in folder and delete; freeze options; exploding the pitches of a part to tracks (MANUAL/Editing_Topics/Common_Editing_Actions.htm); global transpose in the transport (same page). The last two: searched `src/ui` for "explode" and "global transpose" and the command ids. |

## Not checked
A sound card or a visible window; VST3; physical MIDI; DAWproject and `.song` after the round 6 changes; stereo files with
stretching; reversed or looped events inside a part; lossy stems between markers (code only: looks right); folders and
VCA channels inside an imported session; missing media on import beyond the project test; speeds of 400 % (my detector
could not separate the hits, so no figure); scenes.

## Outcome (2026-12-24)

Every claim was checked in the code, in a run or in the manual. Nine of the ten are true; U19 is true only in part. All
of it is fixed and tested (`testRound7` in `tests/arrange_test.cpp`, run as `arrange_test round7`).

| Item | What was done |
|---|---|
| D1 | A rendering cannot follow a tempo change or time inserted inside it. An edit that would put it out of place now unfreezes the track in the same undo step and says so; edits after its end leave it frozen. Covers tempo, insert and remove time, section moves and copies, and import at another tempo. |
| D2 | No input box in the inspector on a frozen track. |
| D3 | A pasted note is folded into the content of a looped part, so it is heard at the cursor and in every pass. |
| D4 | Stems ignore the session's solo buttons. |
| F19 | "As when soloed: with sends, buses and master", on by default: one render per ticked track. Buses and returns give their own output. Off gives the dry channels as before. |
| F20 | Alt over an event replaces its audio and that of the other selected events; Ctrl+Alt that of every event with the same file. Files and pool items. Audio parts and locked events are left alone. |
| F21 | "Duplicate tracks" (settings only) and "Duplicate tracks with their events", in the Track and context menus. |
| U19 | The claim was wrong for the console: dragging a slot to another strip already copied it (`Rack::mouseReleaseEvent`, `Console::dropInsert`), without a test. New: the slot can also be dropped on a track of the arrangement or on the inspector. |
| U20 | Rename file, Show in folder, Remove from the pool (when unused), Delete file (asks, uses the trash). Renaming keeps the old name on disk as well, because undo and saved versions ask for it. |
| U21 | Dialog: keep the original, stop when the sound has died away or a fixed tail, tail length. |
| Part C | PARITY corrected. |

Not run: a drag that crosses two windows (console in its own window), which Wayland may not allow; "Show in folder".
