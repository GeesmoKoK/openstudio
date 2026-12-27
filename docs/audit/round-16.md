# Audit, round 16

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round16`, build `build-audit`; all 62 ctest entries passed. "Run" means a probe of mine
(`tests/probe.cpp`, offscreen, synthetic events, offline engine; a fake driver with 480 + 480 frames of latency for D2);
"Test" means the copy's own tests cover it; "Code" means reading only. Line numbers are those of the copy.

## Part A. Round 15 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1, D4 Escape in the editors | Met for the note editor | Test. Audio editor not run |
| D2 points in a closed folder | Met | Test |
| D3 transients of a looped event | Met | Test; reversed not run |
| D5 "&" and overflow arrow | Met | Test |
| F43 channel as input | Partly | Run: a print of live playing is late (D2); two ways to make a loop stop the engine (D1). Code: output, send and sidechain choices refuse loops (`feeds`, `mixer_ops.cpp:204`) |
| F44 punch crossfade | Met | Run, real auto punch: 10 ms and auto fades at both ends; take message: also over reversed, looped and grouped events and an audio part. A punch under 20 ms, or starting exactly where an event ends, is a hard join |
| F45 send follows the pan | Met | Run: pre-fader on a stereo source in balance, stereo, dual, mono and with pan automation, send levels equal the channel's |
| U43 input shown and chosen | Met | Test |
| U44 command search | Partly | Run: opened twice gives one field; runs editor commands on an editor that is not on screen (D3) |
| U45 clip counter | Partly | Run: lost when the mixer is rebuilt, blind while it is hidden (D4) |

### Defects, worst first

**D1. A routing loop can still be made with a channel input, and from then on the engine ignores every edit.**
Run, way 1: audio track Print takes its input from folder Box (which holds Wave). Drag Print into Box in the track list
(`ops::moveTrack`, `src/ui/arrange/ops.cpp:1397`). The message "routing feedback loop detected" appears; Wave is then
given a file at 0.1 instead of 0.4 and Main still plays 0.4; loading the session into the engine again fails.
Run, way 2: store a mix scene while Print has a send to bus Drums, remove the send, choose Drums as Print's input,
recall the scene (`mix::recallScene`, `src/ui/mixer/mixer_ops.cpp:358`): same error, the send and the input are both set.
Neither path asks `mix::feeds`. The failed load keeps the old graph (`src/core/engine_bridge.cpp:37`,
`engine/core/build.cpp:325`). Code: a saved session in this state would open with the engine never loading it. The drag
also closes loops made of sends or sidechains, older than round 15.
Acceptance: the drag and the recall either refuse, or drop the input, send or sidechain that would close the loop, and
say so; after both probes an edit is still heard.

**D2. Live playing printed through a channel input lands late by the device's round trip.**
Run: a mic track with monitoring on, routed to a bus; Tape takes the bus in, Direct takes the same hardware input.
The same click is recorded at 2.13333 s on Tape and 2.11333 s on Direct: 20 ms apart, the 480 + 480 frames of the driver.
A take from a channel is compensated only by the source's plug-in latency (`engine/core/process.cpp:717`,
`engine/core/record.cpp:66`, `ev.b == 3`). Code only: an instrument played from a keyboard and printed this way is late by
the output latency. Acceptance: when the source carries a live input (or live MIDI), the take lands where Direct does;
prints of recorded material stay as they are now.

**D3. The command search runs editor commands while the editor is closed.**
Run: select a note in the note editor, close the editor, Ctrl+K, type "delete notes", Enter. The note is deleted in a part
that is not on screen; only the undo list says so. The finder lists every command (`src/ui/shell/dialogs.cpp:283`) and
`note.delete` acts on the remembered selection (`src/ui/editors/editors.cpp:310`). Code only: "Paste notes"
(`editors.cpp:330`) pastes into the last opened part, not the arrangement. Run: twelve titles appear twice ("Mute",
"Quantize", "Zoom in", "Record arm"...), told apart only by the key or a tooltip.
Acceptance: with no editor on screen, its commands are not offered or do nothing; the list shows each command's group.

**D4. The clip counter forgets and misses clips.**
Run: one over gives "1 clip"; add a track and it reads "0 clips" (every strip, Main's too, is recreated,
`src/ui/mixer/mixer.cpp:840`). Hide the mixer, play twice over 0 dB, show it: "0 clips" (`Console::polled` returns when
not visible, `mixer.cpp:811`). Acceptance: the count lives outside the strip, counts with the mixer hidden, and only a
click or Main's fader resets it.

## Part B. New differences

### Functional

#### F46. Dragging an arranger section moves only its label
**Reference.** MANUAL/Arranging_Topics/ArrangerTrack.htm: moving a section takes along everything in that stretch on all
tracks (events, markers, tempo changes, automation); Ctrl+Alt while dragging moves the section alone, Alt copies it, and
dropping it between two others inserts it.
**OpenStudio.** Run: section 0..4 qn over an event, dragged to 8..12 qn: the event stays at 0. `GlobalLanes::move` writes
only the region's start and end (`src/ui/arrange/globals.cpp:238`). The content moves only through the menu command
"Move section to cursor".
**Impact.** Rearranging a song by dragging its parts is what the track is for; here it silently desynchronises the labels.
**Acceptance.** Dragging a section moves its content as "Move section to cursor" does, as one undo step; Alt copies;
Ctrl+Alt moves only the section; edges still resize only the section.

#### F47. Chords cannot be extracted from instrument parts
**Reference.** MANUAL/Arranging_Topics/Chord%20Track.htm: selected instrument parts are dragged onto the Chord track, or
"Extract to Chord Track" in their menu, and the track is filled with the chords recognised in the notes.
**OpenStudio.** Code: chords are only typed one at a time (`globals.cpp:310`, `:398`); no command or drop for it. Searched
`extract`, `chord` in `src/ui/arrange`. A chord namer already exists (`chordName`, `src/ui/editors/midi_ops.cpp:92`).
**Impact.** A played progression has to be named and typed by hand, bar by bar.
**Acceptance.** "Extract to chord track" on the selected instrument parts writes one chord per change (per bar is enough),
replacing those in that stretch, as one undo step.

#### F48. No time-scale drag in the Tempo track
**Reference.** MANUAL/Arranging_Topics/Tempo_Track.htm: with Ctrl held in the Tempo track, a barline is dragged to the
spot in a recording where that bar really falls; the tempo of the section is set to fit and a new tempo point is added.
**OpenStudio.** Code: the tempo lane only drags a point's position and value or toggles a glide
(`globals.cpp:233`, `:334`); no modifier is read on press (the only `ControlModifier` there is wheel zoom). Searched
`time scale`, `timescale`. "Detect tempo" and typing points remain.
**Impact.** Fitting the grid to a free-time take means guessing numbers until the barlines line up.
**Acceptance.** Ctrl+drag from a barline to a time changes the tempo of the segment before it so that the bar falls there,
puts a point at that bar, and leaves audio where it is in seconds.

### UI

#### U46. The track column cannot open the instrument
**Reference.** MANUAL/Recording_Topics/Instrument_Tracks.htm: F11 opens the instrument editor of the selected instrument
track, and the track column has a selector for which instrument the track plays.
**OpenStudio.** Run: F11 is full screen and no command opens the selected track's instrument. Code: the header only draws
the instrument's name (`src/ui/arrange/tracklist.cpp:210`), with no click handler; the editor opens from the inspector,
the console or the performance window.
**Impact.** The most used window of an instrument track takes an extra panel every time.
**Acceptance.** F11 and a click on the name in the header open the selected track's instrument; the header can also
change it. Full screen gets another key.

#### U47. Mix scenes cannot be named
**Reference.** MANUAL/Mixing_Topics/Scenes.htm: a scene can be given a name when stored, and its menu has Rename Scene.
**OpenStudio.** Run: storing gives "Scene 2" without asking (`mixer.cpp:1315`); the scene menu offers the recalls, Update
and Delete, nothing to rename (`mixer.cpp:1171`).
**Impact.** After three scenes there is no telling which is which.
**Acceptance.** Each scene has "Rename...", undoable; the new name is kept by "Update from console".

#### U48. Arranger sections cannot be coloured
**Reference.** MANUAL/Arranging_Topics/ArrangerTrack.htm: a section's menu has a colour square that changes its colour.
**OpenStudio.** Code: a stored colour is drawn (`globals.cpp:52`, `:57`) but nothing sets it; otherwise five colours are
handed out by order, so reordering sections recolours them. The section menu (`globals.cpp:334-365`) has no colour entry.
**Impact.** Verses and choruses cannot be told apart consistently.
**Acceptance.** "Colour..." and "Default colour" in the section menu; the colour stays with the section.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Recording: "also with other channels as input" | Loops by dragging into a folder or recalling a scene (D1); prints of live input are late (D2) |
| Mixer: "a clip counter on Main" | Resets when the console is rebuilt, does not count while hidden (D4) |
| Files: "a search for commands" | Runs editor commands on a closed editor (D3) |
| Global: "arranger sections (create, duplicate, delete)" | Accurate, but dragging is not listed under Missing (F46) |
| Missing | Add chord extraction, tempo time-scale drag, instrument key, scene names, section colours until built |

## Not checked
- Real audio devices, VST3 plug-ins, a physical controller. The program in a visible window.
- Escape in the audio editor; transients of a reversed looped event; punch over stretched events (audio after the split
  differs in the render, not told apart from the stretcher restarting); punch by hand; loop recording with auto punch.
- Freeze, bounce, export, duplicate and import of a track that monitors another; save and reopen of one; the clip counter
  with the mixer detached.
- Manual pages were read as text on 2026-12-27.

## Outcome (2026-12-27)

The four defects and the six differences were checked in the code; the manual pages were not opened a second time. All are
done and tested (`testRound16` in `tests/arrange_test.cpp`, run as `arrange_test round16`), without a sound card. The tests
of D1 (the drag), D2 and D3 were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | A track is not taken into a folder that it hears, and a message says why. A recalled scene leaves out the sends and sidechains that would close a loop and says how many (sidechains not tested). A session that was saved with a loop still does not play until the loop is undone by hand. |
| D2 | A take from a channel that carries a monitored input is put back by the round trip of the device as well; from a keyboard, by the output latency (this one is not tested). An armed instrument that also plays a part counts as recorded material. |
| D3 | With the note editor closed its commands are not offered and do nothing; copy, cut and paste act on the events. Each result shows its group. |
| D4 | The console counts, hidden or not; only a click or the fader of Main in the console sets it to 0. |
| F46 | Dragging a section moves its content, with markers, chords, keys, lyrics, tempo and signatures (keys, lyrics and signatures not tested); dropped on another section it goes to its nearer side. Alt copies, Ctrl+Alt moves the label alone. "Move section to cursor" and "Duplicate section" do the same; before, they lost the markers and chords. |
| F47 | "Extract to chord track" in the menu of the events: a chord per beat, or per bar when the notes are broken up. There is no dragging onto the track. |
| F48 | Ctrl+drag in the tempo track takes the nearest bar line to where that bar is played. Audio stays where it is, except on tracks set to stretch. |
| U46 | F11 and a click on the name in the track column open the instrument; the arrow beside it changes it. Full screen is now Shift+F11. |
| U47 | "Rename..." in the menu of each scene. |
| U48 | "Section colour..." and "Default section colour". |
