# Audit, round 9

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/audit9` (after the round 8 fixes), built there; all 47 ctest entries passed. "Run" means a probe of
mine (`build/audit9/tests/probe.cpp`: commands, synthetic events, offscreen renders, `processBlock`, sandboxed HOME).
"Test" means a test of the project. "Code" means reading only. Line numbers are those of the copy, under `src/` unless
said otherwise.

## Part A. Round 8 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 unfreeze keeps what was added | **partly** | Test. A copy of the rendering made while frozen is deleted, new D3 (run). |
| D2 freeze and bounce keep the sidechain | met | Test (key from a bus). Code for keys through sends. |
| D3 solo and stems keep the sidechain | **partly** | Test and run for a key chosen on the insert. A key that comes through a sidechain send is heard at full level, new D1 (run). |
| F22 nudge notes | met | Test. Run: also moves notes in the drum and score views. Trimmed parts: new D4. |
| F23 duplicate and insert | **partly** | Test for the basic case. Ranges, layers and automation: new D2 (run). |
| F24 copy and paste channel settings | met | Test. Code: onto Main, onto a VCA (level only), onto itself and after the source was deleted look right. |
| U22 input and output for the selection | met | Test. |
| U23 effect dropped on the sends | met | Test. Code: Main and VCA have the send rack disabled. |
| U24 source count and list | met | Test. |

Also run: solo switched on and off four times during `processBlock` with an insert-side key: the key stays silent and the
largest sample step is that of the source itself (no click). A chain of keys (A from B, B from C) and a key sent to the
hardware outputs add nothing to the output.

### Defects, worst first

**D1. With a sidechain SEND, solo does not keep the key silent.** Run: steady tone on Pad with `sonora.ducker`, Kick with
a send to Pad switched to "Send to the sidechain input" (Alt+E). Level during a kick hit: solo Pad gives **0.354** (the
kick, at full level, expected about 0); solo Kick gives **0.283** of pad before the hit (expected 0). The solo sets count
a sidechain send as an audio path (`engine/core/build.cpp:343`, used at `engine/core/process.cpp:803`), so the sender is
an "ancestor" of the soloed track and fully audible. "Export stems, as when soloed" uses the same solo (code).
`song_reader.cpp:590` makes such sends from `.song` files.
Acceptance: the same two numbers as with the key chosen on the insert: solo Pad gives the ducked pad only, solo Kick
gives the kick only.

**D2. Duplicate and insert does not make room in several ordinary cases.** Run, `edit.duplicateInsert`:
(a) a range 2-4 beats inside an event of 0-6: the event is not split or moved, the copy lands on top (0-6 and 4-6);
(b) a track with a layer: the main event after the copy moves from 2 to 4, the layer event under it stays at 2;
(c) volume automation under the moved event stays where it was.
`ops::rippleShift` (`ui/arrange/ops.cpp:326`) moves only events of the pasted lane that start at or after the point
(`ui/arrange/commands.cpp:272` calls it through `paste`).
Acceptance: material after the insertion point, including the tail of an event that crosses it, its layers and its
automation, is later by the duplicated length; nothing overlaps.

**D3. Unfreeze deletes copies of the frozen audio.** Run: freeze a track, select the rendering, press Duplicate (copy at
2-4 beats, not locked), unfreeze: the copy is gone. `ops::unfreeze` (`ui/arrange/ops.cpp:744`) drops every event that
plays the rendering's file. Code, same line: a session frozen by the earlier version has no `mediaId`, so every locked
event goes, also one the user added and locked.
Acceptance: only the event that freeze itself made is removed.

**D4. Nudge left hides the first note of a trimmed part.** Run: part of 8 beats trimmed to start at beat 2, note on its
first beat, Alt+Left: the note is no longer heard and no longer visible inside the part. The limit is the start of the
content, not of the part (`ui/editors/editors.cpp:365`).
Acceptance: a note that was audible stays audible (stop at the part start, or extend the part).

## Part B. New differences

### Functional

#### F25. Automation does not follow events
**Reference.** An "Automation follows events" option makes the curve under an event move with it.
MANUAL/Arranging_Topics/Arranger%20Options.htm
**OpenStudio.** Run: an event with a volume point under it, dragged to 3 beats: the point stays. No such option in the
commands or in `ui/` (searched "follow"). Only inserted or deleted time and pasted ranges carry automation.
**Impact.** Moving a chorus or a vocal line leaves its fades and rides behind, on other material.
**Acceptance.** With the option on, moving or duplicating an event moves the points within its span; off, as today.

#### F26. Layers cannot follow their events
**Reference.** A per-track "Layers Follow Events" option keeps the takes underneath together with the event on top when it
is moved or duplicated. MANUAL/Editing_Topics/Comping.htm
**OpenStudio.** Run: drag a comped event: the layer take stays at the old place. No such option (code, searched "follow"
and the inspector).
**Impact.** After moving a verse, its alternate takes no longer line up and cannot be comped without moving each one.
**Acceptance.** With the option on, the layer events under a moved event move by the same amount.

#### F27. A folder cannot be edited as a whole
**Reference.** A closed folder shows one summary block per passage that can be moved, sized, cut, copied and duplicated.
MANUAL/Arranging_Topics/Folder_Tracks.htm
**OpenStudio.** The folder row only paints the children (`ui/arrange/canvas.cpp:117-127`); hit testing returns nothing
for it (`canvas.cpp:429`), and a range dragged on it holds the folder alone, which has no events (code).
**Impact.** Moving a drum section means opening the folder and selecting the events of every track.
**Acceptance.** Dragging the summary block of a closed folder moves the events of all its tracks in one undo step.

### UI

#### U25. A folder track has no record and monitor buttons
**Reference.** Folder tracks have mute, solo, record and monitor, which act on every track inside.
MANUAL/Arranging_Topics/Folder_Tracks.htm
**OpenStudio.** Folders get only mute, solo and automation (`ui/arrange/tracklist.cpp:49-54`). Run: Record arm on a
selected folder arms the folder only; the audio track inside stays unarmed.
**Impact.** Arming a drum kit is one click per microphone.
**Acceptance.** Both buttons on the folder, and Shift+R and U on it, set all tracks inside.

#### U26. No pre-fader metering
**Reference.** A meter's context menu switches all meters to read before the fader.
MANUAL/Mixing_Topics/The_Console.htm
**OpenStudio.** The meter button cycles peak, RMS and LUFS (`ui/mixer/mixer.cpp:1210`); meters are always post-fader, and
there is no other switch (code, searched "preFader" and "pre-fader" in `ui/`).
**Impact.** Gain staging cannot be checked on a channel whose fader is down.
**Acceptance.** With the switch on, moving a fader does not change that channel's meter; the setting is kept.

#### U27. The track list cannot filter
**Reference.** It has a name filter field and ready filters (empty, soloed, with events in the loop, and others).
MANUAL/Arranging_Topics/Track_List.htm
**OpenStudio.** The Track list window is a tick list with "Show all" (`ui/shell/dialogs.cpp:988-1030`); hiding is one tick
at a time (code). The console has a find command, the arrangement does not.
**Impact.** In a 60-track session, showing only the vocals or hiding empty tracks takes dozens of clicks.
**Acceptance.** Typing part of a name shows only the matching tracks; "hide empty tracks" hides them in one action.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Tested: "solo keeps sidechain keys working unheard" | Not for keys through sidechain sends (D1). |
| Tested: "things added while frozen stay after unfreezing" | Not for copies of the rendering (D3). |
| Tested: "duplicate and insert" | Only the simple case (D2). |
| Tested: "nudging notes by the grid or a bar" | Tested in the note view only; the trimmed-part edge is D4. |
| Untested: switching solo during playback with a key | Still true for the project; my probe found no problem. |
| Missing | Lacks: automation follows events (F25); layers follow events (F26); editing a closed folder (F27); record and monitor on folders (U25); pre-fader metering (U26); track list filters (U27). |

The Tested and Missing tables were not checked line by line against the tests.

## Not checked
A sound card or a visible window; VST3 (freeze, duplicate, paste of settings with them); MIDI links; by running: freeze of
a track keyed by a folder, a muted track or one with a VCA, sessions saved and reopened while frozen, sessions frozen by
the previous version, duplicated frozen tracks, PFL and AFL with a key, solo-safe with a key, paste of channel settings on
buses, VCA and Main (these were read only or not at all); playback delay on a keyed track when frozen; `.song` sessions
with sidechain sends. Scratch files of this round are in `build/audit9` (`tmp/`, `tests/probe.cpp`, one `probe` target
added at the end of that copy's `CMakeLists.txt`).

## Outcome (2026-12-24)

Every claim was checked in the code or in the manual, and is true. All of it is fixed and tested (`testRound9` in
`tests/arrange_test.cpp`, run as `arrange_test round9`).

| Item | What was done |
|---|---|
| D1 | Sidechain sends no longer count as a path for solo. Rendered: solo of the pad gives the ducked pad only, solo of the kick gives the kick only. |
| D2 | `ops::makeRoom` splits what crosses the place and moves everything after it on all lanes, with the automation. |
| D3 | The rendering is known by the id of its event. For sessions frozen before that, it is the first locked event that plays the rendering's file (or, with no file noted, the first locked one). |
| D4 | A note that is heard stops at the start of the part; one trimmed away, at the start of the content. |
| F25 | "Automation follows events" (Edit menu, Options; on by default): dragging, copying, nudging, typed start, ripple, duplicate and moved ranges. On another track, only the lanes that track can have. Not for cut and paste. |
| F26 | "Layers follow events" in the inspector of each track, off by default. A longer take is cut where the event on top begins and ends. |
| F27 | A closed folder shows one block per passage, with a lane per track. Drag, size, split, erase, mute, copy, duplicate. Events stay on their tracks. |
| U25 | Record and monitor buttons on folders; Shift+R and U do the same. |
| U26 | Right click on a meter: peak, RMS, LUFS, pre-fader. For all channels, kept between sessions. |
| U27 | Filter field in the track list (comma separated; it does not change the session and ends when the window is closed) and a menu: selected, at the cursor, in the loop, soloed, hide empty. |
| Part C | PARITY corrected. |
