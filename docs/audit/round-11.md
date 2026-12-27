# Audit, round 11

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round11` (after the round 10 fixes), built in `build-audit`; all 57 ctest entries passed. "Run" means
a probe of mine (`tests/probe.cpp`, target `probe` added at the end of the copy's `CMakeLists.txt`: commands, clicks,
offline renders, sandboxed HOME in `tmp/home`). "Test" means a test of the project. "Code" means reading only. Line
numbers are those of the copy, under `src/` unless said otherwise.

## Part A. Round 10 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 takes are never erased, wait in an extra layer | **partly** | Run: nudge away and back and four undos restore the layer. The waiting take is then treated as the take of the neighbouring event (D2). |
| D2 ripple moves automation and takes | **partly** | Run: points and position are right for delete, duplicate and paste. After a ripple delete the deleted event's take stays under the next one (D1). |
| D3 follow in seconds across a tempo change | met | Run: ripple delete and ripple duplicate. Duplicate and insert, which does not use `follow`, is still wrong (D3 below). |
| D4 one function moves a range | **partly** | Run (the call the canvas makes) and test. Takes travel. A locked event is copied and loses its automation (D4). |
| D5 pasted takes go to a layer | met | Test only. |
| D6 adding a track empties the filter | met | Test only. |
| Part A: room made keeps what is over a locked event | met | Test only. |
| F28 preview at song tempo, looped | **partly** | Test for tempo and loop. Run: not in step when Play is pressed afterwards (D5). |
| F29 marker recall, stop, list | **partly** | Test, plus run: stop works, but not while the loop is on (D6). |
| F30 input follows the selection | met | Run: with undo and redo of an edit in between, the armed track still matches the selection. No physical keyboard. |
| U28 favourites and recent | met | Test only. |
| U29 all inserts off and back | met | Run: including one switched on by hand in between. |
| U30 performance window | met | Test only. |

### Defects, worst first

**D1. Ripple delete puts the deleted event's take under the event that moves in.** Run: Ripple on, "Layers follow
events" on, events a 0-4, b 4-8, c 8-12, takes ta, tb, tc in "Take 1". Select a, Delete: b is at 0-4, but "Take 1" holds
**ta** 0-4 under it, and tb is in a new layer "Take 1 (moved)". Delete b: c has ta under it, and tc is in a third layer
"Take 1 (moved)". Dragging a range 0-4 onto 4-8 does the same: tb stays under a, ta goes to "(moved)".
`ui/arrange/commands.cpp:234` removes only the events (`ops.cpp:332`), then `follow` finds the old take in the way
(`putTake`, `ops.cpp:672`). The project's D2 test only counts four takes (`tests/arrange_test.cpp`, after line 1475).
Acceptance: after deleting a with ripple, the take under b in "Take 1" is tb; ta is gone with its event or is the one
set aside.

**D2. A waiting take is handed to the neighbouring event.** Run: a 0-4, b 4-8, takes ta, tb. Nudge a right one beat (ta
waits in "(moved)" at 1-5). Nudge b right one beat: "Take 1" holds tb 4-5, **ta** 5-6, tb 6-9, and ta is cut to 1-4. b
took a's take along and left its own first beat behind. A range copy of 4-8 in that state copies ta for beat 4-5 instead
of tb. `ops.cpp:640` and `:648`: anything waiting "stands for that stretch" of its home layer, whoever moves or copies.
Acceptance: moving or copying b takes tb 4-8 whole and leaves ta under a.

**D3. Duplicate and insert moves automation by beats, past a tempo change.** Run: 120 BPM, 60 BPM from beat 8; 2 s audio
events a (beats 0-4) and b (4-8), volume points 0.5 s and 1.5 s into b. Select a, Alt+D: b is at beats 8-10, the points
are 1.0 s and 3.0 s into it, the second after its end. `makeRoom` shifts events and points by `len` beats
(`ops.cpp:800`), but an audio event keeps its seconds. Room made for a range goes the same way (code).
Acceptance: the points stay 0.5 s and 1.5 s into b.

**D4. Moving a range over a locked event copies it and strips its automation.** Run: locked event 0-4 with volume points
at beats 1 and 3; drag the range 0-4 to 8 (`ops::moveRange`, as `canvas.cpp:893` calls it). Result: the locked event at
0-4 **and** an unlocked copy at 8-12; the points are now at 9 and 11 only. `copyRange` (`ops.cpp:697`) copies locked
events, `cutRange` (`:891`) leaves the event but erases the points under it. The copy probably predates round 10.
Acceptance: a locked event is neither copied by a move nor loses its points.

**D5. A preview loop already playing does not fall into step when Play is pressed.** Run: song at 120, a 120 bpm loop
previewing while stopped, then Play twice at different moments: the first beat of the preview comes 0.287 s and 0.131 s
after the start. The phase is set only when the file is handed over (`engine/core/engine_impl.h:64`). The manual's own
advice is to start playback first (MANUAL/The_Browser_Topics/Files_Tab.htm), so this is minor, but the Outcome says "in
step with playback".
Acceptance: after Play, the loop's beats fall on the song's.

**D6. "Stop playback here" does nothing while the loop is enabled.** Run: marker with stop at beat 8, loop 0-2 beats
enabled, play from beat 6 (past the loop): playback passes the marker and goes on. `engine/core/process.cpp:882` requires
`!loopOn`. Nothing says so.
Acceptance: the marker stops playback whenever the playhead reaches it outside the loop, or the program says why not.

## Part B. New differences

### Functional

#### F31. A layer cannot be heard on its own
**Reference.** Each layer has a Solo button (or S); only that layer's content then plays on the track, one layer per
track. MANUAL/Editing_Topics/Comping.htm
**OpenStudio.** The "o" button, called "Audition layer" in the code, only unmutes the layer
(`ui/arrange/tracklist.cpp:237`), so the take plays **on top of** the main lane. Run: main 0.250, take 0.125; after
clicking the button the output is 0.375. The engine already has lane solo that silences the main lane
(`engine/core/build.cpp:415-421`), but nothing in `ui/` sets it (searched `solo` with `lane`).
**Impact.** Takes cannot be compared: every audition is main plus take.
**Acceptance.** A solo on a layer row plays only that layer; soloing another moves it.

#### F32. No "Loop follows selection"
**Reference.** A switch (Alt/Ctrl+Alt+P, transport menu and bar) makes the loop surround every edit selection.
MANUAL/Editing_Topics/Common_Editing_Actions.htm
**OpenStudio.** Only the one-shot command "Loop the selection", Shift+P (`ui/arrange/commands.cpp:130`). Searched
`loopFollows`, `followsLoop`, `loop follows` in `ui/`. Code.
**Impact.** While editing or mixing, each new passage needs the extra command.
**Acceptance.** With the switch on, selecting a range or events moves the loop to them.

#### F33. A track cannot be disabled
**Reference.** "Disable/Enable Track" in the track's menu unloads its inserts to save CPU and memory.
MANUAL/Recording_Topics/Audio_Tracks.htm
**OpenStudio.** No disable. There is mute, bypass of inserts, and freeze, which renders the track first. Searched
`disableTrack`, `trackDisabled`, `"disabled"` in `ui/` and `engine/core/build.cpp` (only the recording mode
`DISABLED`). Code.
**Impact.** Old takes of a part and alternative sounds keep costing CPU, or must be deleted.
**Acceptance.** A disabled track is greyed, silent and costs no plug-in time; enabling brings it back as it was.

### UI

#### U31. No pan control in the track header
**Reference.** The track header has a panning slider under the level slider.
MANUAL/Recording_Topics/Audio_Tracks.htm
**OpenStudio.** The header draws the buttons, a volume fader, the input and a meter (`ui/arrange/tracklist.cpp:49-80`
and `paintEvent`); `pan` appears there only as a lane name and in the MIDI link menu. Code.
**Impact.** Panning from the arrangement needs the mixer or inspector.
**Acceptance.** A pan control on tall enough headers, double-click to centre, one undo step per drag.

#### U32. No Mono switch on the output
**Reference.** Every stereo output channel has a Mono switch for listening to the mix summed.
MANUAL/Mixing_Topics/The_Console.htm
**OpenStudio.** No button. Main can only be cycled through its pan modes to MONO (run: STEREO, DUAL, BINAURAL, MONO,
four presses; `ui/mixer/mixer_ops.cpp:106-114`). That is a setting of the session with an undo step, applied in the
graph (`engine/core/process.cpp:489`), so it would also be exported (code, not rendered).
**Impact.** The everyday mono check is slow and easy to leave in the mix.
**Acceptance.** One button on Main sums what is monitored, and does not change the export or the undo history.

#### U33. No "Cursor follows edit position"
**Reference.** A toolbar switch moves the playback cursor to the start of the events selected, to notes selected or
moved, and to a moved marker. MANUAL/Editing_Topics/Common_Editing_Actions.htm
**OpenStudio.** Run: cursor at 0, click on an event at beat 8: the event is selected, the cursor stays at 0 (only a click
on empty space or a range sets it, `ui/arrange/canvas.cpp:1017`). Searched `followEdit`, `editFollow`, `cursor follows`.
**Impact.** Hearing the event just picked takes a second click on the ruler or "Loop the selection".
**Acceptance.** With the switch on, selecting an event puts the cursor at its start; off by default is fine.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Tested: "duplicate and insert ... with layers and automation", "across tempo changes too" | Not across a tempo change (D3). |
| Tested: "layers following their events" | Takes change events (D1, D2). |
| Tested: "stopping playback" (markers) | Not with the loop enabled (D6). |
| Tested: "layers and comping" | A layer cannot be auditioned alone (F31). |
| Missing | Lacks: layer solo (F31), loop follows selection (F32), disable track (F33), pan in the track header (U31), output mono switch (U32), cursor follows edit (U33). |

The Tested and Missing tables were not checked line by line against the tests.

## Not checked
A sound card or a visible window; VST3; MIDI hardware. U28 and U30 by my own probe; D5, D6 of round 10 and the locked
room fix beyond their tests; marker list and recall during recording; a session saved and reopened (stop flags, parked
inserts, armed tracks); folders and frozen tracks with the round 10 changes; D4 above by mouse; loop wrap or relocation
while previewing. The manual pages for the marker track and arranger options came back without their text.

## Outcome (2026-12-27)

The six defects were checked in the code and reproduced by a test before or while they were fixed; the six differences were
checked in the code only, and their manual pages were not opened a second time. All are done and tested (`testRound11` in
`tests/arrange_test.cpp`, run as `arrange_test round11`), except where a line below says otherwise.

| Item | What was done |
|---|---|
| D1 | With ripple, the takes under a deleted event or range go with it, and the next event keeps its own. Undo brings them back. Without ripple they stay, as before. Moving a range onto another event still leaves that one's take in its layer and sets the arriving one aside: nothing is erased there. |
| D2 | A waiting take belongs to the event it lies under most, and only goes with that one. |
| D3 | Room is made in seconds for audio events: their automation and takes keep their place inside them. |
| D4 | A locked event stays when its range is moved, with its automation and takes. Copying a range still copies it. |
| D5 | A preview loop falls into step when playback starts or jumps. |
| D6 | "Stop playback here" works outside the loop while the loop is on. Inside the loop it is still ignored. |
| F31 | "S" on each layer row, and in its menu: only that layer is heard, takes waiting for it included. No key for it. |
| F32 | "Loop follows the selection" (Ctrl+Alt+P, Transport menu, Options), off by default. Events and ranges. It keeps the loop on or off as it was and is not an undo step. |
| F33 | "Disable / enable track": silent, plug-ins unloaded, greyed, not armed; with all that is in a folder. The state of VST3 plug-ins is stored first (tested with a built-in effect only). |
| U31 | Pan beside the level in the track header, where the list is wide enough; double-click centres. |
| U32 | "Mono" in the mixer bar, and a command: only what is heard, not the session nor an export. |
| U33 | "Cursor goes to what is selected" (Edit menu, Options), off by default, not during playback. Tested with events; selected and moved notes and moved markers are written but not tested. |
