# Audit, round 10

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/audit10` (after the round 9 fixes), built in `build-audit`; all 48 ctest entries passed. "Run" means a
probe of mine (`build/audit10/tests/probe.cpp`: commands, synthetic mouse events, offline renders, `processBlock`,
sandboxed HOME). "Test" means a test of the project. "Code" means reading only. Line numbers are those of the copy, under
`src/` unless said otherwise.

## Part A. Round 9 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 solo and sidechain sends | met | Run, buses in between (key from a bus through a send, keyed effect on a sub bus): solo of pad, sub, kick and key bus all give what is expected. |
| D2 duplicate and insert makes room | met | Run: range and event, with layers and automation. A locked event after the point stays (as locked events do), but the automation under it moves away. |
| D3 unfreeze keeps copies | met | Test only. |
| D4 nudge in a trimmed part | met | Test only. |
| F25 automation follows events | **partly** | Run. Drag, Alt+drag onto itself and one undo are right. Ripple delete and ripple range duplicate do not carry it (D2); across a tempo change it lands wrong (D3). |
| F26 layers follow events | **partly** | Run. Takes are lost on nudge and on a move to another track (D1); ripple delete (D2), tempo changes (D3), ranges (D4). |
| F27 folder as blocks | met | Run, with a nested folder: move, Alt+drag, size, split. Locked and frozen tracks stay behind, without a word. |
| U25 record and monitor on folders | met | Test and code. |
| U26 pre-fader metering | met | Run: mono track, bus and Main, fader down and muted track. LUFS values not read. |
| U27 track filter and show commands | **partly** | Run: a track added while the filter is on is invisible but selected (D6). |

### Defects, worst first

**D1. "Layers follow events" destroys takes that did not travel with the event.** Run, switch on: events A 0-4 and C 8-12,
one long take 0-16 underneath. Nudge A right by one beat: the take is now 1-5 and 5-16; beat 4-5 of the neighbouring
material is gone and 0-1 is empty. Nudge back left: 0-4 and 5-16, the hole at 4-5 stays. Second run: a comped event
dragged onto another track that had its own take 0-16: that take is now 4-16, its first four beats deleted. Copies do the
same at their destination. `ui/arrange/ops.cpp:804` erases the takes already there on every lane index that receives one.
Acceptance: nudging right and back restores the layer as it was; the destination track's own takes are kept (in another
layer if the places collide).

**D2. Ripple moves events without their automation or takes.** Run, Ripple on, both "follow" switches on, events A 0-4,
B 4-8, C 8-12 with takes and volume points at 4, 6, 8: delete A. B and C move to 0-4 and 4-8; all takes and points stay
where they were, so A's take now sits under B. Same for Delete of a range and for the Erase tool. Ripple + range
Duplicate (and range Paste that carries points) pushes B to 8-12 and leaves its point at 5. `ui/arrange/commands.cpp:224`,
`:230`, `ui/arrange/canvas.cpp:909` never call `ops::follow`; `commands.cpp:247` and `:296` skip it for ranges.
Acceptance: after each of these, the points and takes of a pushed event are at the same place inside it.

**D3. Across a tempo change, what follows an audio event lands at the wrong place.** Run: 120 BPM, 60 BPM from beat 8.
2 s audio event at beat 0, volume points 0 s and 1.5 s into it, others at beats 19 and 21. "Move to cursor" at beat 16:
the event is at 12-14 s; the second point is at 15 s, after the event, and the unrelated point at beat 19 is erased.
A take starting 1 s into a 2 s event now starts 2 s after it, wholly outside. `ops::follow` (`ui/arrange/ops.cpp:733`,
`:755`, `:780`) shifts by beats and uses the old length in beats, while the event keeps its length in seconds. Audio
events are in seconds by default.
Acceptance: the point and the take are still 1.5 s and 1 s into the event; nothing outside its new span is erased.

**D4. Moving or copying a range treats takes wrongly, with the switch on or off.** Run: A 0-4 with a take, Range tool
drag to 12: the take stays at 0-4 **and** a copy appears at 12-16, identical with "Layers follow events" off. Range
Duplicate copies the take even with the switch off. `ops::copyRange` (`ui/arrange/ops.cpp:629`) takes every lane;
`canvas.cpp:893-897` erases only the main lane.
Acceptance: on, the takes move with the range; off, they stay and no copy is made.

**D5. Pasting a range on a track with fewer layers stacks the hidden take on the main lane.** Run: copy the range of D4,
select a new track, Paste: two events at 0-4 on the main lane (`A` and its take), both audible.
`ui/arrange/ops.cpp:671` sets `lane = -1`.
Acceptance: the layer is created on that track (or the take is left out).

**D6. A track added while the filter is on is hidden and selected.** Run: filter "vox", Add audio track: the new track
is not shown and is the selection, so the next Delete tracks or Freeze acts on something unseen.
`ui/arrange/state.cpp:245` prunes the selection only when the filter text changes.
Acceptance: a newly added track is shown, or the filter is cleared.

## Part B. New differences

### Functional

#### F28. The browser preview ignores the song
**Reference.** The preview player can play at the session tempo (on by default) in sync with playback, loops the file
(on by default), and has a level fader and a position that can be dragged. MANUAL/The_Browser_Topics/Files_Tab.htm
**OpenStudio.** One "Listen" button and "listen on select" (`ui/shell/browser.cpp:132-146`). The engine is sent the path
and a fixed gain of 0.8 (`browser.cpp:262`; `engine/core/engine.cpp:320`). Code; searched `preview` and `listen` in the
browser and the engine command.
**Impact.** A loop cannot be chosen against the song: it plays once, at its own speed and at one level.
**Acceptance.** With the song at 120, previewing `x_100bpm.wav` plays it at 120 and repeats it; the level can be changed.

#### F29. A marker cannot be called up directly, nor stop playback
**Reference.** A Recall Marker key asks for a number and jumps there, during playback too; each marker has "Stop at
Marker"; the Marker inspector lists all markers. MANUAL/Arranging_Topics/Using_the_Marker_Track.htm
**OpenStudio.** Only previous and next marker. Searched `recall`, `goto`, `stopAt`, `Stop at`, `markerList` in `src/`.
**Impact.** Jumping between verse and chorus to compare takes repeated presses; rehearsal takes cannot stop by
themselves.
**Acceptance.** A command jumps to marker N; a marker set to stop halts playback there.

#### F30. Hardware input does not follow the selected track
**Reference.** "Instrument Input follows Selection" and "Audio Input follows Selection" arm and monitor the track that is
selected and release the others. MANUAL/Arranging_Topics/Arranger_Options.htm
**OpenStudio.** A hardware keyboard reaches a track only if it is armed or monitored (`engine/core/process.cpp:374`); no
such option (searched `follows selection`, `inputFollow`, `armFollow`). The computer keyboard does go to the selection
(`ui/shell/virtual_keys.cpp:64`). Code.
**Impact.** Trying sounds or parts on several instruments means arming and disarming by hand each time.
**Acceptance.** With the option on, selecting an instrument track makes the controller play it and only it.

### UI

#### U28. No favourites or recently used effects and instruments
**Reference.** Both tabs offer Favorites (set from the context menu) and the ten most recent plug-ins, and can sort by
folder, vendor or type. MANUAL/The_Browser_Topics/Instruments_and_Effects_Tabs.htm
**OpenStudio.** Fixed category groups, sorted by name, plus search (`ui/shell/browser.cpp:298-311`). Searched
`favourite`, `favorite`, `recent`, `vendor` in `ui/`.
**Impact.** With a real VST3 folder, the same few plug-ins are searched for again every time.
**Acceptance.** A plug-in can be marked as favourite and a "Recent" group lists the last ones inserted; both are kept
between sessions.

#### U29. No button to switch all inserts off and on
**Reference.** "Activate All Inserts" in the Arrange view turns off every insert in the session, and restores the earlier
states when pressed again. MANUAL/Mixing_Topics/Effects_Signal_Routing.htm
**OpenStudio.** Only per insert and per channel (`mixer.insert.bypassAll`, `ui/mixer/mixer.cpp:1267`, acts on the
selected channels). Searched `bypass all`, `all inserts`, `activateAll`.
**Impact.** Comparing the mix with and without processing means selecting every channel, and channels already bypassed
get switched on by the toggle.
**Acceptance.** One control bypasses all and a second press restores exactly what was bypassed before.

#### U30. No performance monitor per plug-in
**Reference.** A window lists CPU use of each insert and instrument, with a box to deactivate it and double-click to open
it. MANUAL/Mixing_Topics/Metering.htm
**OpenStudio.** Total CPU, disk and dropouts in the transport (`ui/shell/bars.cpp:306`). Searched `performance`,
`per plug` in `ui/`.
**Impact.** When dropouts appear, the heavy plug-in is found by switching them off one at a time.
**Acceptance.** A list of inserts and instruments with their load and an on/off box.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Tested: "automation following moved and duplicated events" | Not under ripple (D2) nor for audio across a tempo change (D3). |
| Tested: "layers following their events, per track" | Loses takes (D1); D2, D3, D4. |
| Tested: "ripple" | Events only (D2). |
| Tested: "track list filter by name" | A track added while filtering is hidden and selected (D6). |
| Missing | Lacks: preview at session tempo and looped (F28); marker recall and stop at marker (F29); input follows selection (F30); favourites and recent plug-ins (U28); all inserts on/off (U29); performance monitor (U30). Also FX chains and track presets, noted in round 2 (F4) but neither built nor listed. |

The Tested and Missing tables were not checked line by line against the tests.

## Not checked
A sound card or a visible window; VST3; MIDI links and a hardware MIDI keyboard (F30 is from the code). By running: D3 and
D4 of round 9; folder record and monitor; automation in lanes based on seconds; automation follow with events on several
tracks at once or onto a track with automation of its own; layers that are locked or shared parts; folder mute, erase,
stretch, slip, range tool and context menu; filter while tracks are renamed back or are inside folders; LUFS values before
the fader; solo with PFL or AFL. F28 to F30 and U28 to U30 rest on reading the code and the manual. Scratch files of this
round are in `build/audit10` (`tmp/`, `build-audit/`, `tests/probe.cpp`, one `probe` target added at the end of that
copy's `CMakeLists.txt`); the probe also wrote test audio to the session scratchpad.

## Outcome (2026-12-24)

Every claim was checked in the code or in the manual, and is true. All of it is fixed and tested (`testRound10` in
`tests/arrange_test.cpp`, run as `arrange_test round10`), except where a line below says otherwise.

| Item | What was done |
|---|---|
| D1 | Following never erases in a layer. A take whose place is taken goes to an extra layer "... (moved)" that remembers its own; it returns when there is room, and the empty extra layer goes. |
| D2 | Ripple (delete, erase, delete range, paste, duplicate) moves automation and takes with the events. |
| D3 | What follows an audio event is moved in seconds, as the event is. |
| D4 | One function moves a range (`ops::moveRange`). Takes travel only when the track says layers follow. Sections always take all layers. |
| D5 | Pasted takes go to a layer, which is made when the track has none. |
| D6 | Adding a track empties the filter, in the dialog too. |
| Part A | Room made by duplicate and insert leaves the automation over a locked event. |
| F28 | "Song tempo" and "Loop" (both on), level and position under the file list. The tempo of a file comes from the pool or from its name; a file with neither plays at its own speed. Rendered: a 100 bpm loop beats at 120 and in step with playback. |
| F29 | "Go to marker number..." (J), nine direct commands without a key, "Stop playback here" on a marker, and a list of markers. Playback goes on from the marker it stopped at. Ignored while recording. |
| F30 | Two switches (Track menu, Options), off by default. Not a step in the undo history. Not tried with a physical keyboard. |
| U28 | "Favourites" (right click) and "Recent" (ten) on top of both lists, kept between sessions. Not sorted by vendor. |
| U29 | "Inserts" under the track list, and a command. Instruments go on playing. Undo works as for any edit. |
| U30 | View, Performance: load of each insert and instrument, a box to turn it off, double-click to open. The double-click is not tested. |
