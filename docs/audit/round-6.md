# Audit, round 6

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen snapshot of 2026-12-22 after the round 5 fixes, built in a scratch directory; all 44 ctest entries passed, and
`arrange_test round5` passed alone. "Run" means a probe of mine in that copy (synthetic events and direct calls,
offscreen renders, sandboxed HOME). "Test" means a test of the project. "Code" means reading only. Line numbers are those
of the snapshot, under `src/` unless said otherwise.

## Part A. Round 5 fixes

| Item | Verdict | Evidence |
|---|---|---|
| N1 quantize while recording lengthens the take | met | Test. |
| N2 strip silence on looped events | met | Test. |
| N3 hidden events selected and deleted | partly | Test for the two reported ways. A third way remains, see R7 (run). |
| N4 `.song` file tempo and stretch mode | met | Test. |
| N5 versions of a replaced session | met | Test. |
| N6 Tab, hidden and folder tracks | met | Test. |
| N7 Alt at a junction | met | Test. |
| F13 quantize audio | not met as heard | The markers are right, the sound is 80 ms late with the default "Keep pitch". See R1 (run). |
| F14 part transpose and velocity | met | Test. Gap in recording, R5. |
| F15 audio parts | partly | Merging, trim, stretch and dissolve: test, and a render identical to the loose events (run). Crossfades at a part edge fail, R2 (run). |
| U13 note fields | met | Test. |
| U14 input on the track | partly | Test. Wrong on frozen tracks, R6 (run). |
| U15 loop fields | met | Test; TIME based loops by reading. |
| Bend marker correction | partly | Stored and drawn positions agree (test) and a split changes nothing with Keep pitch off (run). What is heard with Keep pitch on does not agree, R1. |

### Defects, worst first

**R1. Every stretched or pitched event with "Keep pitch" plays 70-85 ms late.** This is the default, so it hits audio
quantize, bend markers, Speed, Pitch, Alt-drag stretching, loops fitted to the tempo and stretching tracks. Run, offline
render of a file with a hit every 0.5 s:

| Setting | Hit expected at | Hit heard at |
|---|---|---|
| speed 100 % | 0.500 | 0.500 |
| speed 125 %, Keep pitch off | 0.400 | 0.400 |
| speed 125 %, Keep pitch on | 0.400 | 0.470 |
| speed 100.5 %, Keep pitch on | 0.500 | 0.577 |
| pitch +2 st | 0.500 | 0.578 |

Run, Q command (event at 0.1 s, grid 1 beat): hits expected at 0.5, 1.0, 1.5 are heard at 0.586, 1.093, 1.591, so
quantizing gains almost nothing; with Keep pitch off they are at 0.509, 1.008, 1.512. A steady tone shows a 40-80 ms
hole at the start of the event and at each bend marker (every span is a new piece for the stretcher), and a split
through a stretched event leaves a hole at the cut. `testRound5` passes because `detectTransients` accepts a pre-echo of
about -40 dB at 0.491 s. Likely place (code): the pre-roll in `engine/core/disk.cpp` (`renderClip`) trusts
`latencySamples()`, which is just the frame length (`engine/dsp/src/timestretch.cpp:22`).
Acceptance: in a render, the first sample of each hit above 10 % of full scale is within 5 ms of its expected place for
the table above and for Q; a steady tone has no 10 ms window 1 dB under its level at the event start, at a marker or at a
split.

**R2. No crossfade at the edge of an audio part.** Run, three events cut from one steady tone, the first two merged with
G, then X with the third (200 ms): the part stays at full level while the third fades in, the level rises 6 dB and then
drops in one step (RMS 0.34, 0.55, 0.67, 0.34; loose events 0.34, 0.44, 0.48, 0.34). X lengthens the part past its
content (`ui/arrange/ops.cpp:447`), so the last inner event is not "at the edge" and `partEvents` drops automatic
fades (`:1012-1014`). Run, event moved over the end of a part whose last inner event has a short fade of its own (comped
and stripped events all have one): same hump, because the part's automatic fade is skipped when the inner event already
has a fade.
Acceptance: a render with the part equals the render with its events loose, for X and for an overlap made by moving.

**R3. A tempo change on a stretching track leaves gain envelopes and fades where they were.** Run: 4 s event with a gain
envelope dropping at 2 s and a 2 s fade in; double the tempo: the event is 2 s long, speed 200 %, envelope points and
fade are unchanged, so the drop never happens and the fade covers the whole event. `ops::stretch` scales envelopes,
`retimeImpl` (`ui/arrange/ops.cpp:665-673`) scales only speed and bend markers. Predates round 5.
Acceptance: envelope points and fade lengths keep their place in the audio.

**R4. Merging instrument parts unmutes muted ones.** Run: G on an audible part and a muted one: the muted notes are heard
in the merged part (`ui/arrange/ops.cpp`, MIDI branch of `glue`, ignores `mute`). Code: the same branch expands the notes
of a looped part but takes its controllers from the first pass only, while the engine repeats them.
Acceptance: a merge does not change what is heard.

**R5. Recording into a transposed part sounds different from what was played.** Run: part with Transpose +12, overdub,
play C3 (60): it is heard an octave up. Code: step input stores the played pitch too; Velocity has the same effect.
Acceptance: what is recorded or step entered plays back as played.

**R6. A frozen instrument track shows "MIDI_ALL" as its input and offers audio inputs.** Run: freeze, the track box reads
`MIDI_ALL` (raw code), the menu lists "Input 1-2" and so on; choose one and unfreeze: the instrument track is left with a
hardware audio input and no longer takes MIDI. `ui/arrange/tracklist.cpp:65-70`, `266-281`.
Acceptance: a frozen track has no input selector, or unfreezing restores the input.

**R7. Hidden events can still be selected and deleted.** Run: hide a track, Pool tab, "Select the events that use it",
Delete: the hidden event is gone (`ui/shell/browser.cpp:170`). The selection is cleaned only when the document changes
(`ui/arrange/state.cpp:95`). Code: the same command also selects events on closed layers.
Acceptance: that command selects only what is shown.

**R8. The new commands in the menus.** Code: the event context menu lists "Merge events" and "Quantize" twice
(`ui/arrange/canvas.cpp:1050-1051`, `ArrangeView::menu` does not remove repeats). The Event menu in the menu bar lacks
"Quantize at 50 %", "Restore timing" and "Dissolve audio part" (`ui/shell/main_window.cpp:557-558`).
Acceptance: each appears once, in both menus.

## Part B. New differences

### Functional

#### F16. Notes cannot be cut, copied or pasted, and those keys act on the whole part
**Reference.** Notes are cut, copied, pasted and duplicated like events. MANUAL/Editing_Topics/Note%20Editor.htm
**OpenStudio.** The editor registers no such commands (`ui/editors/editors.cpp`, `commands()`), so the keys fall through
to the arrangement. Run, with real shortcut dispatch and the note editor focused: Ctrl+A, Ctrl+C, Ctrl+V gives a second
part; Ctrl+A, Ctrl+X removes the part from the track (undo step "Delete events").
**Impact.** A phrase cannot be copied to another bar or part, and the habitual keys damage the arrangement.
**Acceptance.** With the editor focused the three keys act on the selected notes, paste goes to the cursor in the open
part, and no event is touched.

#### F17. Export stems cannot choose what to export
**Reference.** The dialog has lists of tracks and channels to tick, muted ones unticked; the range can also be between
markers, one set of files per marker. MANUAL/Saving,%20Import%20and%20Export/Export_Stems_from_your_Session.htm
**OpenStudio.** `createExport` (`ui/shell/dialogs.cpp:530-590`) has no list and sends no track ids, so the engine writes
every non-VCA track (`engine/core/render.cpp:57-61`), though it already accepts a list. Ranges: session, loop, selection.
**Impact.** Sending three tracks to someone means exporting all and deleting files.
**Acceptance.** Stems offers a tick list, muted tracks off by default, and writes one file per ticked entry.

#### F18. Tracks cannot be imported from another session
**Reference.** "Import Session Data" picks tracks of another song, with or without events, layers, automation, inserts
and sends, and also its tempo, marker and chord tracks.
MANUAL/Saving,%20Import%20and%20Export/Import%20Session%20Data.htm
**OpenStudio.** Import takes audio and MIDI files only (`ui/shell/main_window.cpp:444`); opening a session replaces the
open one. Searched for "import session", "session data", "import tracks".
**Impact.** A vocal chain or a finished part from another song has to be rebuilt.
**Acceptance.** Chosen tracks of a `.tram` or `.song` are added to the open session with their media, in one undo step.

### UI

#### U16. One event cannot have its own colour
**Reference.** The event's context menu has a colour bar next to its name. MANUAL/Editing_Topics/Events.htm
**OpenStudio.** Only "Track colour" exists (`ui/arrange/commands.cpp:539-544`); the context menu starts with tools and
"Rename event" (`ui/arrange/canvas.cpp:1050`).
**Impact.** Takes, verses or fixes cannot be told apart at a glance.
**Acceptance.** The selected events can be given a colour and put back to the track's.

#### U17. Ctrl+wheel zooms the other way round
**Reference.** Ctrl+mouse wheel zooms the arrangement vertically; the wheel over the timeline zooms horizontally.
MANUAL/Editing_Topics/Navigating_With_Zoom.htm
**OpenStudio.** Ctrl+wheel on the arrangement zooms horizontally (`ui/arrange/canvas.cpp:1060`), as the ruler wheel
already does; no wheel gesture changes track heights (`ui/arrange/tracklist.cpp:444`).
**Impact.** The learned gesture does something else.
**Acceptance.** Ctrl+wheel over the arrangement changes track heights.

#### U18. No previous and next marker buttons in the transport
**Reference.** The transport starts with these two buttons. MANUAL/Fundamentals_Topics/Transport_Controls.htm
**OpenStudio.** `marker.previous` and `marker.next` exist as commands, but `createTransport` (`ui/shell/bars.cpp:220-290`)
has no button for them.
**Impact.** Moving between song sections needs the keys or the menu.
**Acceptance.** Two buttons beside the transport controls run those commands.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Tested: "audio quantized by its transients", "bend markers", "loops fitted to the tempo" | The tests check marker and speed values, and a detector that accepts a pre-echo. Heard late with default settings (R1). |
| Tested: "audio parts (... fade, stretch ...)" | No test for a crossfade with a part (R2). |
| Tested: "hiding tracks" | See R7. |
| Tested: "input selector on the track" | See R6. |
| Missing | Lacks: note cut, copy and paste; event colour; import of tracks from another session; choice of tracks and marker ranges in stem export; shared copies of audio parts (the reference has them, MANUAL/Editing_Topics/Common_Editing_Actions.htm; "Duplicate shared" refuses them, `ui/arrange/commands.cpp:257`). |

## Not checked
Real-time playback with a sound card (R1 was measured in offline renders; playback fills its buffer with the same
`renderClip`, by reading); anything in a visible window; VST3; physical MIDI; DAWproject round trip of part transpose;
layers, comping, ripple, bounce and freeze with audio parts; note fields with several parts open or in a looped part;
`.song` files from the reference program; whether R1 also happens with the other stretch algorithms.

## Outcome (2026-12-24)

Every claim was checked in the code, in a render or in the manual, and is true. All of it is fixed and tested
(`testRound6` in `tests/arrange_test.cpp`, run as `arrange_test round6`).

| Item | What was done |
|---|---|
| R1 | The stretcher now says how much it must read ahead and how much of its output to drop (`TimeStretcher::lead`), so the first sample is the right one. Measured as the first sample above 10 %, no detector: within 5 ms for the table of this report and for Q. A steady tone stays within 1 dB at the start, at markers and at splits. |
| R2 | X opens the events at the edge of the part, and automatic fades are measured against the neighbours before the part is taken apart. The render equals the one with loose events. |
| R3 | Envelopes and fades are scaled with the event. |
| R4 | Muted parts become muted notes; controllers of looped parts are repeated. If all are muted, so is the result. |
| R5 | Recorded and stepped notes are stored so that they sound as played. |
| R6 | A frozen track shows no input selector. |
| R7 | The command skips hidden tracks and closed layers and says so; it now also finds files used inside audio parts. |
| R8 | Each command once in the context menu, all of them in the Event menu. |
| F16 | Ctrl+X, C and V act on notes while the note editor has the focus. |
| F17 | A tick list with All, Not muted and None; "Between each marker" writes a folder per marker. |
| F18 | File > Import from another session, for `.tram` and `.song`, as one undo step. |
| U16, U17, U18 | Event colour in the menus and the inspector; Ctrl+wheel changes heights and Ctrl+Shift+wheel the time scale, also in the note editor; two marker buttons in the transport. |

Found while fixing, not in the report: stretched files whose sample rate differs from the session's were read at the
wrong speed, and transients were placed up to 10 ms before the attack. Both corrected and tested.
