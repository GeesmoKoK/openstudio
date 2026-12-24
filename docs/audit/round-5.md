# Audit, round 5

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen snapshot of 2026-12-22 after the round 4 fixes, built in a scratch directory; all 43 ctest entries passed. "Run"
means a probe of mine in that copy (synthetic events and direct calls, offscreen, sandboxed HOME). "Test" means a test
of the project. "Code" means reading only. Line numbers are those of the snapshot, under `src/` unless said otherwise.

## Part A. Round 4 fixes

| Item | Verdict | Evidence |
|---|---|---|
| E1 version restored into another session | met | Test (`testRound4`): dialog closes, `restoreVersion` refuses. See N5 for another way in. |
| E2 moving shared parts unlinks them | met | Test (cut and paste, range drag); section move and cut of both linked parts (run). |
| E3 controller cancels a pressed drag | met | Test. |
| E4 step cursor jumps to a deleted note | met | Test (`mixer_editors_test.cpp`). |
| E5 Save as empties the version list | met | Test. See N5. |
| E6 metronome dialog stale | met | Test for click level after undo; the other fields by reading. |
| F4 reloading the same VST3 preset | met | Code only (`mixer.cpp:945` captures first); needs a VST3 window. |
| F10 loops follow the session tempo | met | Test (tempo from the name). Typing "File tempo" has no test. See N4. |
| F11 level of unmonitored armed track | met | Engine test. |
| F12 return to start switch | met | Test. |
| U10 one edge for two events | met | Test. Side effect, N7. |
| U11 new track by dragging below | met | Test. |
| U12 hiding tracks | met | Test; `.song` keeps the flag (run). See N3 and N6. |

### Functions added at the same time

Computer keyboard: nothing found (test; code). Strip silence, quantize while recording and Tab have the defects N2, N1
and N6.

### Defects, worst first

**N1. Quantize while recording can delete the next bar.** A note played slightly before the end of a take is rounded up
onto the bar line (`ui/arrange/state.cpp:585`). The new part is then extended by a whole bar (`:595`), and in Replace
mode that bar is erased (`:604`). Run: take from 0, grid 1 beat, record mode Replace, one note at 3.8, a part in bar 2:
the take covers 0.0 to 8.0 and the bar 2 part is gone. Without quantize the take is 0.0 to 4.0 and the part stays. In a
loop recording the same note also lands after the loop end instead of on its downbeat (code). One undo restores it.
Acceptance: quantizing never makes the take longer than what was played, nor erases material outside it.

**N2. Strip silence cuts a looped event down to its first pass.** `loudParts` reads the source through `srcAt`
(`ui/arrange/ops.cpp:813`), which does not wrap `loopSource`; everything after the first pass reads as silence. Run: a
2 s file looped over 8 s (16 beats): the dialog says "Events: 1 now, 4 after", and the last one ends at beat 3.44.
Acceptance: repeats are analysed like the first pass, or looped events are refused with a message.

**N3. Invisible events can be selected and deleted.** Two ways, both run:
- `edit.selectAll` and `edit.selectToEnd` test only the track's own `hidden` flag (`ui/arrange/commands.cpp:182`), so a
  track inside a hidden folder is included: hide folder, Ctrl+A, Delete removes its events.
- Unticking a track in the Track list keeps its events selected (`ui/shell/dialogs.cpp:821`); Delete removes them. The
  "Hide track" command does clear the selection.

Acceptance: nothing that is not shown is or stays selected.

**N4. `.song` loses the file tempo and the stretch mode.** Run: import `x_100bpm.wav` on a stretching track, save as
`.song`, reopen: speed is still 120 %, file tempo is 0 and tempo mode is unset, so a later tempo change no longer
moves the audio. `.tram` keeps both.
Acceptance: both survive the `.song` round trip, or the save warns.

**N5. Save as over an existing session mixes the two version lists.** `ui/shell/session.cpp:256` copies versions into the
target's folder without looking at what is there. Run: B has version "bver", A has "aver", save A as `b.tram`: both are
listed for the new B, and restoring "bver" puts the old B's content into A's session. An equal file name is skipped
without a word (code).
Acceptance: the replaced session's versions are moved aside or clearly marked.

**N6. Tab and hidden or folder tracks.** `ui/arrange/state.cpp:182-188` does not look at `hidden`, and takes only AUDIO
tracks that are themselves selected. Run: Tab goes to a transient of a hidden track; with a folder selected, Tab does
nothing although its audio tracks have transients.
Acceptance: hidden tracks are skipped; a selected folder stands for its children.

**N7. Smaller.** In the lower fifth of a junction Alt-drag resizes both events instead of time stretching the left one:
`ui/arrange/canvas.cpp:597` takes the junction before looking at Alt (run). Alt-stretch still works higher up.

## Part B. New differences

### Functional

#### F13. Quantize does not quantize audio
**Reference.** Q on an audio event detects transients, places bend markers and stretches the audio onto the grid; Alt+Q
does it at 50 %, Shift+Q restores the timing; grouped tracks are quantized together.
MANUAL/Editing_Topics/Transient_Detection_and.htm
**OpenStudio.** Q on audio moves only the event's start (`ui/arrange/ops.cpp:450`). The editor's Quantize acts on notes
(`ui/editors/editors.cpp:216`). Bend markers have to be placed and dragged by hand.
**Impact.** Tightening drums, bass or a double-tracked guitar is done hit by hit.
**Acceptance.** Q on an event with off-grid hits leaves the event in place and puts its transients on the grid, one undo
step; a restore command removes it; grouped events share the reference transients.

#### F14. Instrument parts have no Transpose or Velocity of their own
**Reference.** The part inspector has a non-destructive Transpose (-24 to +24) and Velocity.
MANUAL/Editing_Topics/Track_and_Event_Inspectors.htm
**OpenStudio.** The part section of the inspector has name, start, end, loop, mute and lock only
(`ui/shell/inspector.cpp:284-323`). Transpose up/down rewrites the notes, in every shared copy
(`ui/arrange/commands.cpp:405-416`). The `.song` reader warns that part velocity is not applied and that part
transposition is not heard (`format/song_reader.cpp:243-247`).
**Impact.** A chorus cannot be an octave up or softer while staying linked, and imported songs can sound at the wrong
pitch.
**Acceptance.** Both fields exist per part, are heard, leave the notes untouched, differ between shared copies, and
`.song` values are applied.

#### F15. No Audio Parts
**Reference.** G turns several audio events into one Audio Part that moves and copies as a unit; it can be dissolved
again. MANUAL/Editing_Topics/Common_Editing_Actions.htm
**OpenStudio.** G ("Merge events") joins contiguous pieces of one file; anything else is rendered to a new file
(`ui/arrange/commands.cpp:323-329`).
**Impact.** A comped or edited phrase is either many loose events or a print that can no longer be re-edited.
**Acceptance.** Merging unrelated audio events gives one container, without rendering; dissolving returns the events with
their fades and gains.

### UI

#### U13. Notes have no numeric fields, and new notes are always velocity 100
**Reference.** The note editor's inspector edits start, end, length, pitch, velocity and mute of the selection, and sets
the default velocity and length. MANUAL/Editing_Topics/Note%20Editor.htm
**OpenStudio.** No such panel. The velocity of drawn notes is a fixed 100 that no control changes
(`ui/editors/session.h:20`); the note length can only be chosen while Step is on (`ui/editors/editors.cpp:45`).
**Impact.** Exact values and soft ghost notes need drawing first and dragging after.
**Acceptance.** With notes selected their values can be typed; default velocity and length are settable and used by the
pencil.

#### U14. No input selector on the track
**Reference.** The input selector is in the track's control area, under the fader.
MANUAL/Recording_Topics/Audio_Tracks.htm
**OpenStudio.** The track list has buttons and a fader (`ui/arrange/tracklist.cpp:49-69`). Input is chosen in the
inspector, one selected track at a time, or in the console.
**Impact.** Checking and assigning inputs before a take means visiting every track or opening the console.
**Acceptance.** A tall enough audio or instrument track shows its input and lets it be changed.

#### U15. No loop start and end fields in the transport
**Reference.** The transport has editable fields for the left and right locators, switchable to loop length.
MANUAL/Mixing_Topics/Looping_During_Mixing.htm
**OpenStudio.** The transport has only the Loop button (`ui/shell/bars.cpp:227`); the range is set by dragging in the
ruler or from a selection.
**Impact.** The loop cannot be read or typed exactly, and it also defines the punch and export ranges.
**Acceptance.** Start and end are shown beside the Loop button and accept typed positions, one undo step.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Tested: Arrange "loops fitted to the tempo from a file tempo (typed, or read in the file name)" | Only the name is tested. No test types "File tempo", runs "Fit to the session tempo" or "Stretch imported loops". |
| Tested: Arrange "strip silence", "hiding tracks"; Recording "notes quantized while recording" | Covered, but see N2, N3, N1. |
| Limits of `.song` | Lacks: file tempo and stretch mode are lost (N4). |
| Missing | Lacks audio quantize, part transpose and velocity, Audio Parts, note value fields and default velocity, input selector on the track, loop fields. |

No entry of Missing that I checked turned out to exist (ACID chunk, zoom toggle and history, tuner, retrospective
recording: searched in the sources).

## Not checked
Real sound card, MIDI controller and VST3 window (so F4 is from code); anything in a visible window; the computer
keyboard with a real keyboard layout; Tab on non-WAV media; `.dawproject` round trip of the new fields; loop recording
with real MIDI input.

## Outcome (2026-12-22)

Every claim was checked in the code and is true. All of it is fixed and tested (`testRound5` in `tests/arrange_test.cpp`,
run as `arrange_test round5`).

| Item | What was done |
|---|---|
| N1 | The length of a take comes from the notes as played. A note whose grid line is outside the part stays as played; in a loop it goes to the downbeat. |
| N2 | `loudParts` wraps looped events. |
| N3 | `ops::hiddenTracks` includes folders; the selection is cleaned in one place whenever something is hidden, by any route. |
| N4 | File tempo, tempo mode and record quantize travel in an entry of our own in the `.song`; the save warns if a file tempo has no place. |
| N5 | The replaced session's versions are moved to "<name> (replaced <date>)" and the user is told. |
| N6 | Hidden tracks are skipped, a folder stands for its tracks. |
| N7 | Alt at a junction stretches the left event. |
| F13 | Q bends audio onto the grid, Alt+Q at 50 %, Shift+Q restores; also for notes. An event with no hit inside it still moves as a whole. |
| F14 | Transpose and Velocity in the inspector, applied in the engine and in the MIDI, DAWproject and `.song` files. Velocity is -100 to +100 % around the written value, because 0 is neutral in the file; the manual describes 0 to 100 %. |
| F15 | G on unrelated audio makes an audio part; "Dissolve audio part" returns the events. In `.song` and DAWproject it is written as its events. |
| U13, U14, U15 | A row of note fields, an input selector on the track, loop start and end in the transport. |

Found while fixing, not in the report: the arrangement stored bend markers multiplied by the speed of the event, while
the engine and the audio editor read them as seconds, so a marker on a stretched event sounded away from where it was
drawn. Trimming, slipping and stretching a bent event also moved its audio. Both corrected and tested.
