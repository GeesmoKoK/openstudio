# Audit, round 23

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round23`, build `build-audit`; 68 of 68 ctest entries passed (without `rtmidi`).
"Run" means a probe of mine: `tests/probe.cpp` (engine alone, organ, offline), `tests/probe2.cpp` (engine alone, two
buses) or `testProbe23` at the end of this copy's `tests/arrange_test.cpp` (`arrange_test p23`, offscreen window). The first
two were built with `tmp/build.sh`. "Test" means the copy's own tests; "Code" means reading only. Line numbers are those of
the copy.

## Part A. Round 22 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 sustain pedal | Partly | Test. Run: the end of a part lifts a player's pedal (D4) and the pedal of an overlapping part (D7) |
| D2 locked events in the audio editor | Met | Code (every edit of the editor looks at the lock) |
| D3 folder reached through a link | Met | Code, not run |
| D4 held over the loop | Partly | Test. Run: phantom key and pedal after record off and on (D2) |
| D5, D6 tempo from audio | Met within the stated limits | Test, Code |
| D7 moved send keeps automation, D8 no doubled send | Met on drag | Test, Code. Run: locked cue send (D8 below) |
| D9 change of clock port | Met | Test, Code |
| D10 repeats | Met for notes that are inside the part | Test. Run: side effect past the end (D5) |
| D11 transpose with overlapping notes | Met | Test, Code |
| F64 groups link inserts and sends | Partly | Test (console). Run: the inspector's racks ignore it (D3) |
| F65 Shift moves an insert, U65 remove all | Met | Test, Code |
| F66 Snap event end | Partly | Test. Run: the start's grid line beats a neighbour (D6) |
| U64 Peak/RMS, U66 envelope bypass | Met | Test, Code |

### Defects, worst first

**D1. "+ Send" in the inspector closes a routing loop, and the engine then refuses the session.** (not from round 22)
Run: bus X sends to bus Y. Select Y: the inspector's "+ Send" offers X; choosing it gives X to Y and Y to X
(`mix::inLoop` true). Run on the engine alone: such a project is not loaded ("routing feedback loop detected",
`engine/core/build.cpp:340`; output 0 where the same project without the second send plays). The bridge then keeps the old
graph and shows the message on every later edit (`src/core/engine_bridge.cpp:37`, Code), so no change is heard until the
send is removed, and a saved session cannot be loaded into the engine. The menu lists every bus and effects channel but
the track itself, without `mix::feeds` (`shell/inspector.cpp:322-327`). The console greys that entry out.
Acceptance: the inspector adds sends through the same function as the console; a target that would close a loop is greyed.

**D2. Punching out and in again by hand writes notes nobody is playing.**
Run: playing, record on, pedal down and a key held, record off, key and pedal released, record on again, one other note
played. The second take contains the released key for its whole length (2.13 quarters from 0) and CC 64 = 127 at its start.
At the stop of a take what is held is kept for "the next pass" (`engine/core/record.cpp:154-156`), but releases are only
captured while `recording && armed` (`engine/core/process.cpp:502`), so one made between the two takes is never seen. The
same transport run, so the generation check does not discard it. By reading, disarming and arming again does the same.
Acceptance: after record (or arm) off and on, only what is really held is in the new take.

**D3. The inserts and sends of the inspector do not go through the mixer's functions.**
Run, two audio tracks grouped with "Inserts" and "Sends" linked: "+ Send" on the first adds a send to it alone. "+ Send" on
a channel that already sends there adds a second send to the same bus. "..." then "Remove" on an insert leaves its
automation lane (`fx:<id>:wet`) on the track. By reading, "+ Insert" and a drop on the inspector (`addPlugin`), "Remove",
"Remove send", the send level and the point menu ignore the group too (`shell/inspector.cpp:102`, `:284`, `:300`,
`:311-327`).
Acceptance: the inspector's racks behave as the console's (group, Alt, no second send, lanes removed).

**D4. The end of a part, or its release at a loop wrap, lifts the pedal a player is holding.**
Run: armed organ track, player's pedal down, a note played and let go; a part with its own pedal ends at 1 s. From 3 to 5 s:
silence. Without the pedal events in the part: 0.41. The lift of the part goes to the instrument as a plain CC 64 = 0
(`engine/core/build.cpp:552-555`, `process.cpp:412-415`) and `livePedal` is not looked at; only the panic of stop, pause and
seek puts a held pedal down again. Loop wrap and replace recording use `liftPart` too (Code).
Acceptance: while the player's foot is down on a channel, a part ending or wrapping leaves the pedal down.

**D5. Double-click on empty grid after a looped part deletes a note.**
Run: content of 4 quarters with a note at quarter 1, part looped to quarter 8. Arrow double-click at quarter 13.5, where
nothing is drawn: the note is gone (1 note before, 0 after). `home()` folds any position into the first pass, also past the
end of the part (`editors/note_view.cpp:285`, `:512-513`). By reading, the pencil refuses to draw there when a note has
that phase (`:346`).
Acceptance: only positions up to the end of the part count as repeats.

**D6. With "Snap event end" on, a grid line near the start wins over the event the end is about to touch.** (low to medium)
Run, grid 1 quarter, snap to events and event end on: an event of 2.2 quarters is dragged so that its start is 0.03 past
quarter 8 and its end 0.11 (4.4 px, inside the 8 px of a magnet) short of the next event. It lands at 8.0 to 10.2 and leaves
a gap of 0.14. The two ends are compared by plain distance (`arrange/canvas.cpp:781`), while `ArrangeState::snap` gives
events, markers, cursor and loop precedence over the grid (`arrange/state.cpp:175-176`).
Acceptance: an end within reach of a magnetic target takes it, whatever grid line is near the other end.

**D7. When the first of two overlapping parts ends, it lifts the pedal the second one holds.** (low)
Run: part A (0 to 4) ends with its pedal down, part B (2 to 16) has its pedal down and a note in quarters 2.5 to 3.5.
At 2.5 to 3.5 s: silence; B alone: 0.29. Only a part that begins exactly at the end of another keeps the pedal
(`engine/core/build.cpp:555`).
Acceptance: the pedal stays down while any part that is playing holds it.

**D8. A locked cue send moved or copied to another channel keeps the old channel's level and pan.** (low)
Run (`mix::moveSend`): channel at -12 dB with a locked cue send, moved to a channel at 0 dB: the send is still at 0.25 and
still marked locked. `copySend` copies the settings and nothing applies the lock again until that fader moves
(`mixer/mixer_ops.cpp:249-259`).
Acceptance: a locked send takes level and pan of the channel it lands on.

## Part B. New differences

The manual pages were opened with WebFetch, which returns a condensed text. None of the six is under Missing, Untested or
out of scope in PARITY.md.

### Functional

#### F67. A range over a seam does not set the crossfade
**Reference.** MANUAL/Editing_Topics/Common_Editing_Actions.htm: besides selecting overlapping events and pressing X, one can
mark a range with the Range tool and press X, which crossfades over it.
**OpenStudio.** Run: two abutting events, range from one quarter before the seam to one after, X: with no events selected
nothing happens; with both selected a 20 ms fade is made and the range is ignored. `event.crossfade` reads only the selected
events and `fadeMs` (`arrange/commands.cpp:490-495`, `ops.cpp:485-509`).
**Impact.** Setting the length of a crossfade at an edit takes dragging both fades; on drum or vocal edits, many times a day.
**Acceptance.** With a range across two adjacent or overlapping audio events of a track, X makes the crossfade exactly that
long, as far as the material allows, on every track of the range.

#### F68. No record offset
**Reference.** MANUAL/Setup_Topics/Advanced_Options.htm: a "Record Offset" in samples for audio, and one in milliseconds for
MIDI, shifts what is recorded to make up for latency.
**OpenStudio.** Code: takes are placed by the latency the driver reports (`engine/core/record.cpp`, `rf->comp`); the Audio
and MIDI pages of the options have no offset (`shell/dialogs.cpp:530-565`); searched `recordOffset`, `record offset`,
`latency` in `src/ui`, `src/core`, nothing. The engine can measure the round trip (`measureLatency`), which nothing in `src/`
calls.
**Impact.** On an interface that reports its latency wrongly every overdub lands late or early and has to be nudged.
**Acceptance.** Two boxes in the options, kept on the computer, added to the placement of audio and MIDI takes.

#### F69. The click cannot be rendered to a track
**Reference.** MANUAL/Recording_Topics/Metronome_Control.htm: a Render button in the metronome setup makes an audio track of
the click, over the whole session or the loop.
**OpenStudio.** Code: the metronome window has levels, sounds, two check boxes and count-in bars, no render
(`shell/dialogs.cpp:1040-1092`); searched `render` with `click` and `metronome` in `src/`, nothing.
**Impact.** A click track for another studio or a session player has to be built by hand from a sample.
**Acceptance.** "Render to track": the click as set up, following tempo and signatures, over the loop if on, else the song.

### UI

#### U67. The group options have no "Editing"
**Reference.** MANUAL/Mixing_Topics/Groups.htm: Editing is one of the group attributes that can be switched on or off.
**OpenStudio.** Code: the engine of the edit link exists (`EDIT`, `arrange/ops.cpp:276-300`), but the "Linked controls" menu
does not list it (`mixer/mixer.cpp:1235`). Console groups (Ctrl+G) are made without it (`mixer/mixer_ops.cpp:406`), groups
made with "Group tracks" with it (`arrange/commands.cpp:734`). Not run.
**Impact.** Drum tracks grouped in the console are not cut and moved together, and nothing on screen changes that; a track
group made in the arrangement cannot have its editing unlinked for one fix.
**Acceptance.** "Editing" among the linked controls, showing and setting `EDIT`.

#### U68. No "Zoom to loop"
**Reference.** MANUAL/Editing_Topics/Navigating_With_Zoom.htm: Shift+L zooms the arrangement to the loop.
**OpenStudio.** Code: zoom in, out, whole session and selection (`arrange/view.cpp:126-127`, `commands.cpp:219-220`);
`zoomToSelection` looks at the range and the selected events, not the loop (`view.cpp:198-208`); searched `zoomLoop`,
`zoom to loop`, nothing.
**Impact.** While looping a passage to edit or mix it, framing it is by hand.
**Acceptance.** A command in the View menu with Shift+L, free of conflicts; without a loop it does nothing.

#### U69. No list of groups
**Reference.** MANUAL/Mixing_Topics/Groups.htm: a Show Groups panel lists the groups, suspends one by the dot beside its
name or all of them, and opens a group's attributes.
**OpenStudio.** Code: groups appear only in the Group button of a member strip (`mixer/mixer.cpp:1220-1243`) and in the
inspector's selector; the one global command suspends all (`mixer.cpp:1434`); no panel, and searched `rename group`, nothing:
a group keeps the name "Group N".
**Impact.** With several groups, finding which is active means opening strips one by one.
**Acceptance.** A list in the console (name, members, active switch, rename, linked controls).

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Mixer: "inserts, sends ... groups (also sharing inserts and sends)" | Not from the inspector (D3); inspector can close a loop (D1) |
| Recording: "loop takes (with what is held as the loop goes round)" | Record off and on writes phantom notes (D2) |
| Arrange: "moved events snapping by their start or their end" | Grid at the start beats an event at the end (D6) |
| Editors: "double-click to add and delete notes" | Deletes past the end of a looped part (D5) |
| Missing | Add range crossfade, record offset, rendering the click, group "Editing" and group list, zoom to loop until built |

## Not checked
- Real audio and MIDI devices, VST3 plug-ins, a visible window.
- Sustain pedal with MPE, channel remap, send-only MIDI tracks, freeze, bounce, export (read only or not at all).
- Loop takes with punch, several armed tracks, quantize while recording, very short loops (read only).
- MIDI clock port change by probe of mine (the copy's test and the code only).
- Audio editor bypass with slicing, merging, export (read only). Range gain on a bypassed envelope changes no sound.
- Folder check, tempo from audio, repeats in the drum editor and score, Peak/RMS with mono channels or another session:
  code only or the copy's tests.
- Scenes recalled after an insert was moved, plug-in windows during a move (read: the window closes).
- Part B: macro controls of channels, loudness display, undo history, accessibility by keyboard were not examined.

## Outcome (2026-12-27)

The eight defects and the six differences were checked in the code; the manual pages were not opened a second time. All
are done and tested (`testRound23` in `tests/arrange_test.cpp`, run as `arrange_test round23`), without a sound card or
MIDI devices. The tests of the eight defects were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | "+ Send" of the inspector greys the channels that would feed back, and a second send to one place is not made. |
| D2 | What is played between two takes of one run is followed, so only what is really held opens the next take. A key pressed in between and still down is in it. |
| D3 | The racks of the inspector use the same operations as the console: groups (Alt for one channel only), automation removed with its insert or send. Moving an insert up or down stays on its own channel. |
| D4 | The pedal of a part and that of the player are kept apart; it goes up when neither holds it. |
| D5 | Past the end of a looped part a double-click deletes nothing; a message says that the part ends before. |
| D6 | The end that an event, marker, the loop or the cursor catches wins over one on a grid line. |
| D7 | The pedal of overlapping parts of a track goes up when the last of them lets go. |
| D8 | A copied send that is tied to the main mix takes level and pan of its new channel. |
| F67 | X with a range over a seam crossfades from its start to its end, as far as the recordings go. Without a seam in the range it does what it did; with none at all, no undo step. |
| F68 | Options: audio in samples, MIDI in milliseconds, below zero for earlier. Applies to recorded inputs, not to takes of other channels. |
| F69 | "Render the click to a track", in the Transport menu and the metronome settings: the loop when it is on, else up to the end of the last bar. |
| U67 | "Editing" among the linked controls. |
| U68 | "Zoom to the loop", Shift+L. |
| U69 | Under the channel list: tick to link, double-click to rename, members in the tool tip; right click for linked controls, selecting the channels and removing the group. |
