# Audit, round 28

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round28`, build `build-audit`; 73 of 73 ctest entries passed (without `rtmidi`).
"Run" means a probe: `tests/probe28.cpp` (includes `arrange_test.cpp`; parts `probeA` to `probeO`, built with
`tmp/buildP.sh`, `tmp/probe28 <letter>`, offscreen, "null" or hand-driven audio driver and a fake MIDI driver).
"Test" means the copy's own tests; "Code" means reading only. Line numbers are those of the copy.
Note: the first `ninja` of this round also ran the build step "RtMidi hotplug test" (ALSA sequencer), which is part of
the build graph; no other real MIDI or audio device was opened by the probes.

## Part A. Round 27 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 menu of a note | Met | Test, Code (`note_view.cpp:573-583`, the eight ids are registered) |
| D2, D3 each track lets go of its own keys | Met while playing; not when the engine stops (D4) | Test, Run (`probeE`; `probeH`: 5 seeds of 250 seeks, stops, loops and graph changes, no key left down) |
| D4 whatever silences the built-in instrument | Met for switch, lane, VCA, folder; Dim solo differs (D8) | Test, Run (`probeG`, `probeL`) |
| D5 crash copy with a session on the command line | Met as far as the offer goes; the page over the session lets keys through (D3) | Test, Run (`probeI`) |
| D6 zoom box under the tracks | Met | Test |
| D7 plug-in delay on MIDI out | Met | Test, Code (`process.cpp` `outNs`) |
| F79 trim automation by range | Partly (D2) | Test, Run (`probeA`, `probeC`) |
| F80 straight drag keeps the time | Met | Test, Code (`canvas.cpp:789`) |
| F81 select muted events | Partly (D1) | Test, Run (`probeF`) |
| U79 Ctrl and Shift on points | Partly (D7) | Test, Run (`probeB`) |
| U80 Shift+Up/Down | Partly (D5) | Test, Run (`probeF`) |
| U81 the tool Ctrl borrows | Met in what was looked at | Test, Code |
| MIDI order with several blocks per callback | Met | Test |

Command ids: every quoted `group.action` literal of `src/ui` and `src/core` was compared with the 428 registered commands
of a main window. What is left are undo merge keys, include names, id prefixes and the `plugin.*` commands, which are
registered when a plug-in window opens (`plugin_editor.cpp:448-462`). No menu or button asking for a missing command.

Save and open: a session with audio, a part, notes, lanes, bus, FX, VCA, folder and a marker comes back identical in
tracks and markers from `.tram`; through `.song` it keeps its tracks, clips and lanes and warns of inputs and the built-in
instrument; the same `.tram` with every `extra` removed opens and plays (`probeN`). Crash recovery: the copy's test.

### Defects, worst first

**D1. With a range set, "Select muted events" then Delete removes what is not muted.** (F81)
Run (`probeF`): a part "keep" on track 1, a muted part on track 2, a range over "keep" with the range tool, Edit / Select
muted events: one event is selected and the range stays. Delete: "keep" is gone, the muted part is still there.
`src/ui/arrange/commands.cpp:243-250` selects without `s->clearRange()`, and copy, cut and delete take the range first
(`commands.cpp` `copy`, `removeOr`). Select all and Select events on track leave the range as well (`:239-241`, Code).
Acceptance: after the command, Delete removes exactly the muted events (the range is cleared).

**D2. Trimming a range changes the automation outside it when points sit on its borders.** (F79)
Run (`probeC`, real mouse events): volume points at beats 0, 4, 8, 12 (all 0.5), range 4-8, drag down in its upper half:
beat 1 goes to 0.375, beat 3 to 0.125, beat 11 to 0.375. `probeA` shows the same for points laid out as a first trim leaves them, under an adjacent second one. Points and
ranges both snap to the grid, so this is the ordinary case.
`src/ui/arrange/ops.cpp:2076` `there()` uses a tolerance of 1.5 e, so a point at `a` counts as the outer anchor at
`a - e`, which is then not written (`:2078-2081`); the same at `b + e`.
Acceptance: values at every time outside the range are the same before and after, with points at, next to or far from
the borders.

**D3. The start page over an open session lets the keys through to the hidden session.** (round 27 D5, File > Start page, File > New)
Run (`probeI`): a track with one event, both selected, File > Start page. `M` mutes or unmutes the hidden track; `Delete`
removes the hidden event. Nothing on screen changes, so it is not noticed until going back (undoable until then).
The actions stay enabled on the main window while `stack_` shows the page (`main_window.cpp:249`, `:505`).
Acceptance: with the start page in front, only file and application commands work.

**D4. Stopping the engine can leave a note sounding on the external instrument.** (round 27 D2/D7)
Run (`probeE`): 4096-frame buffer, a note at beat 0.02, the device stopped right after the block that holds it. The port
receives `b0 40 00`, `b0 7b 00` and then `90 3c 64`: the note on comes after the panic and nothing follows it.
`engine.cpp:730` stamps the panic with frame 0 of the last block (`silenceOut`, `process.cpp:719-726`), so it sorts before
the note ons of that block still waiting (`disk.cpp:290-298`), and the real driver sends in call order
(`rt_midi_driver.cpp:54-58`). Reached by quitting (`main_window.cpp:479`) or changing the audio device while playing; the
window is the output latency plus the plug-in delay. Also by reading: a stop of the engine sends no MIDI Stop to the
clock port.
Acceptance: after the engine stops no note on follows the last all-notes-off.

**D5. Shift+Down selects the tracks hidden inside a closed folder.** (U80)
Run (`probeF`): Audio 1, a closed folder with Audio 2 and 3. Only two rows are seen; from Audio 1, Shift+Down twice and
thrice selects Audio 2 and Audio 3 too, unseen. Delete tracks (Shift+Del), mute or arm then act on them. Plain Down walks
into the closed folder the same way. `commands.cpp:560` and `:706` leave out `away()` (hidden) only.
With Main selected, Shift+Down leaves no track selected.
Acceptance: keyboard selection moves over the rows that are drawn.

**D6. A VCA assigned to another VCA: the outer fader and mute do nothing.** (older; solo does work, round 20 D8)
Run (`probeO`): a track under V, V under W: with W open, at -12 dB and muted the output stays 0.400 (with the track under
both directly: 0.400, 0.100, 0.000). The console offers it: the Group button of a VCA strip lists "VCA: ..."
(`mixer.cpp:1376-1382`). `process.cpp:305-319` writes a VCA's own level without its `vcas`; `mutedAt` looks one level up
only (`:745`), so notes to a port go on too (`probeL`).
Acceptance: level and mute go down the chain of VCAs, as solo does.

**D7. After any gesture that borrowed a tool with Ctrl, Ctrl no longer keeps a point to one axis.** (U79)
Run (`probeB`): in a fresh window a Ctrl drag (30 px right, 34 down) of a point at beat 4 stays at 4. After one Ctrl drag
on an event (range tool borrowed) the same drag lands on beat 5. `borrowed_` is set at `canvas.cpp:652` only; a press on an
automation lane returns before that line and `mouseMoveEvent` still strips the old key (`:765`).
Acceptance: Ctrl locks the axis whatever was done before.

**D8. Dim solo, and soloing the return track, silence the external instrument altogether.** (round 27 D4, low)
Run (`probeG`): an external instrument track, another track soloed: 0 note ons, also with Dim solo, where a built-in
instrument is still heard turned down. `process.cpp:752` takes `!g.audible[k]` without looking at `soloDim`. Since the
return of the synth is a separate audio track here, soloing that one mutes its source unless the instrument track is set
solo safe (the return on the same track is listed Missing; the Dim solo case is not).
Acceptance: with Dim solo the notes go out; soloing does not leave the user without a way to hear the return.

**D9. Freezing an external instrument track gives a rendering without the instrument and stops the notes.** (low)
Run (`probeG`): freeze accepts the track; played back, no note on reaches the port. The rendering has no MIDI driver
(Code), so the hardware is not in it. No warning. Unfreeze brings it back.
Acceptance: Freeze says why it does not apply to a track with "MIDI to" (or asks first).

## Part B. New differences

Each manual page was opened with a web reader and its text read. None of the six is under Missing, Untested or out of
scope in PARITY.md, and none was found under "New differences" of rounds 1 to 27.

### Functional

#### F82. No "Add tracks for all inputs"
**Reference.** MANUAL/Recording_Topics/Audio_Tracks.htm: the context menu of the track column has a command that adds
one track for every input configured in the audio setup.
**OpenStudio.** Code: the Add tracks dialog asks for a count and a first input, with "Next track, next input"
(`src/ui/shell/dialogs.cpp:955-1006`); the context menu of the column is at `src/ui/arrange/tracklist.cpp:469`. Searched
"all inputs", `allInputs` in `src`, and the 428 command ids.
**Impact.** Starting a band take means counting the interface's inputs and typing the number.
**Acceptance.** A command in the track column's menu and the Track menu adds one audio track per input of the open device,
each with its input, in one undo step.

#### F83. No velocity offset on an instrument track
**Reference.** MANUAL/Editing_Topics/Track_and_Event_Inspectors.htm, Instrument Track: a Velocity field, -100 to 100 %,
raises or lowers the velocity of incoming notes before they reach the instrument.
**OpenStudio.** Code: the track has only "Transpose" (input transpose, `src/ui/shell/inspector.cpp:275`); "Velocity"
exists for one part only (`:396`). Searched `midiVelocity`, `velocityOffset` in `engine/core` (parts only,
`build.cpp:528`).
**Impact.** A keyboard that plays too soft or too hard has to be corrected part by part, after recording.
**Acceptance.** A Velocity field under Transpose on instrument tracks that changes what is played and recorded from the
keyboard, like the input transpose.

#### F84. The events of a track cannot be renamed with it
**Reference.** MANUAL/Editing_Topics/Events.htm: ending the renaming of a track with Shift+Enter gives its name to all the
events on the track.
**OpenStudio.** Run (`probeP`): after renaming the track to "Lead Vox" the event keeps its file name. The name box of the
track takes Enter with or without Shift the same way (`src/ui/arrange/tracklist.cpp:443-458`); "Rename event..." gives a
name typed in a dialog to the selected events (`commands.cpp:602-607`).
**Impact.** Takes recorded before a track was named keep the old names, and renaming them is a select-and-type job.
**Acceptance.** Shift+Enter in the track's name box renames the track and all its events, one undo step.

### UI

#### U82. A double-click on an event's name does not rename it
**Reference.** MANUAL/Editing_Topics/Events.htm: double-click the event's name and type the new one.
**OpenStudio.** Run (`probeP`): a double-click on the name drawn in the event opens no name box or dialog. The handler
opens the editor for a double-click anywhere on the body, or splits in the upper half when the arrow selects ranges or
with the range tool (`src/ui/arrange/canvas.cpp:1195-1202`). Renaming is in the context and Event menus.
**Impact.** Naming takes while editing is a trip through a menu for each one.
**Acceptance.** A double-click on the drawn name opens a box there; elsewhere the double-click does what it does now.

#### U83. No "Hide disabled tracks"
**Reference.** MANUAL/Arranging_Topics/Track_List.htm: the Track Visibility menu has "Hide Disabled Tracks" beside "Hide
Empty Tracks".
**OpenStudio.** Code: show and hide commands are all, selected, at cursor, in loop, soloed and empty
(`main_window.cpp:649`, `dialogs.cpp:1309`); no command id or menu entry for disabled tracks, although tracks can be
disabled (`track.disable`).
**Impact.** Parked takes and unused instruments stay in the way, or are hidden one by one.
**Acceptance.** The command is in the Track menu and in the Show button of the track list.

#### U84. The visibility boxes of the track list cannot be swept
**Reference.** MANUAL/Arranging_Topics/Track_List.htm: dragging quickly across the round buttons hides or shows any number
of tracks.
**OpenStudio.** Run (`probeQ`): in Track > Track list a click on a box hides its track; a drag from the first box over the
next two changes nothing. It is a plain checkable list (`src/ui/shell/dialogs.cpp:1300-1340`).
**Impact.** Hiding a block of twelve drum tracks is twelve clicks.
**Acceptance.** Pressing on a box and dragging gives the boxes passed over the same state.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Arrange: "a range that raises or lowers automation" | Also changes values outside the range (D2) |
| Arrange: "selecting the muted events" | With a range set, what follows acts on the range (D1) |
| Arrange: "several tracks selected with Shift+Up and Down" | Takes tracks hidden in closed folders (D5) |
| Arrange: "points dragged along one axis (Ctrl)" | Lost after a Ctrl tool gesture (D7) |
| Mixer: "VCA" | A VCA under a VCA passes on solo only (D6) |
| Hardware control: "instrument tracks that play external instruments" | Note left on at engine stop, Dim solo and freeze (D4, D8, D9) |
| Missing | Add: tracks for all inputs, velocity of an instrument track, naming events with their track, renaming an event on its name, hiding disabled tracks, sweeping the visibility boxes, until built |

## Not checked
- Real audio and MIDI devices, VST3 plug-ins, a visible window, other languages.
- MIDI out: change of latency while playing only inside `probeH` (stuck keys, not order or timing); an instrument track
  that feeds another, live keys while muted and unmuted, the clock with and without delay: code only or not at all.
- F79: Esc, several tracks, seconds lanes, tempo changes, mute and pan lanes: code only.
- F80: Alt copy, layers, folders, groups: code only.
- U81 with a preference from an older version, Bend borrowed with Ctrl: code only (the stored number is clamped to 1-7).
- Note menu in the drum editor and over looped parts: the copy's tests only.
- Start page: keys other than M and Delete, several files on the command line.
- `.song` round trip was looked at for tracks, clips and lanes only.

## Outcome (2026-12-28)

The nine defects and the six differences were checked in the code and all held; the manual pages were not opened a second
time. All are done and tested (`testRound28` in `tests/arrange_test.cpp`, run as `arrange_test round28`) without a sound
card or MIDI devices. The tests of the nine defects were also seen to fail without their fix. This is the last round for now.

| Item | What was done |
|---|---|
| D1 | The commands that select events clear the range. |
| D2 | A range changes from its start up to its end; what is before and after keeps its values, wherever the points are. A point right on the end stays. |
| D3 | With the start page in front only the File, Tools and Help commands and full screen answer. |
| D4 | "All notes off" goes after everything the last blocks left, and the clock port gets its Stop. |
| D5 | The keyboard goes over the tracks that have a row. With Main selected, Shift+Up takes the last one and Shift+Down does nothing. |
| D6 | Fader, mute and their lanes go down a chain of VCAs. |
| D7 | Ctrl locks the axis again after a borrowed tool. |
| D8 | With Dim solo the notes go out at full level: a port has no level to turn down. Soloing the audio return still silences the instrument, unless its track is solo safe. |
| D9 | Freeze says that the sound of an outside instrument has to be recorded, and changes nothing. |
| F82 | "Add an audio track for each input", in the Track menu and with the right button in the track column. Mono tracks. |
| F83 | "Velocity" in the inspector, -100 to 100 %. Like "Transpose" it changes what the instrument is given, live or from a part; what is recorded stays as it was played. |
| F84 | Shift+Enter in the name box of a track. Events on layers take the name too. |
| U82 | A double click on the name in an event. On the rest it does what it did. |
| U83 | "Hide disabled tracks" in the Track menu and the Show button of the track list. |
| U84 | Dragging over the boxes, in one undo step. |
