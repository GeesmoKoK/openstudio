# Audit, round 26

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round26`, build `build-audit`; 71 of 71 ctest entries passed (without `rtmidi`).
"Run" means a probe of mine: `tests/probeA.cpp` (held keys), `probeT.cpp` (Keep pitch), `probeU.cpp` (reversed events),
all engine alone and offline, built with `tmp/build.sh`; `probeW.cpp` (offscreen window, a copy of `arrange_test.cpp` run
as its parts `probe` and `probe2`), built with `tmp/buildU.sh`; and one `openstudio --screenshot` at 1280x760.
"Test" means the copy's own tests; "Code" means reading only. Line numbers are those of the copy.

## Part A. Round 25 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 a change of input lets go | Met | Test. Change of device and of transposition with a key down: code only |
| D2 the window fits 1280 | Met | Run: at 1280 and 1366, minimum 1217, also with panels toggled and a 12 pt font |
| D3 every pass of a looped event | Met for events. An audio part gives no groove at all (D6) | Test, Run |
| D4 one event inside another | Partly | Test. Run: not when both start together (D4) |
| D5 reversed events pitched and stretched | Partly | Test, Run: "Keep pitch" off is lost with any event pitch (D2); Pitch box with a mixed selection (D5) |
| D6 a monitored track is followed | Met | Test. Run: armed mid-run after 6000 controller messages, with and without loop, key and pedal are in the take. Punch: not run |
| F73 remove all automation | Met | Test. Run: Main too |
| F74 what a start opens | Partly | Test. Run: a waiting recovery copy is not offered (D1) |
| F75 sections from markers | Met | Test, Code |
| U73 click on the Main strip | Met | Test, Code, screenshot at 1280 |
| U74 larger panner | Met. Esc applies a half-typed number instead of dropping it (one undo step) | Test, Run |
| U75 instrument list | Met | Test, Code |

Reversed events: the first sample of a click came where expected with the standard stretcher and Tape at 48 and 44.1 kHz
(speed 1 and 1.25, within 60 samples); WSOLA up to 9 ms and granular 4 ms late, inside what PARITY.md already states.

### Defects, worst first

**D1. With "Open the last session" a recovery copy left by a crash is not mentioned.** (F74)
Run (`probeW`): a recovery file of a dead process plus `start` = `page`: the start page offers it. `start` = `last`: the
last saved session opens and nothing is said. `none`: the same with an empty session (as the old "no start page" did).
`src/ui/shell/main_window.cpp:240-246`; only the start page lists recoveries (`src/ui/shell/dialogs.cpp:139`).
The user sees yesterday's save and takes the work since then for lost.
Acceptance: when a recovery copy is waiting, every start setting shows it (the start page, or a question).

**D2. With "Keep pitch" off, any event Pitch switches Keep pitch on again.**
Run (`probeT`, 440 Hz file, speed 50 %, Keep pitch off): Pitch 0 gives 220 Hz (right); +0.01 st gives 441 Hz; +12 st gives
880 Hz instead of 440. Reversed events the same, which before round 25 followed the speed. `engine/core/disk.cpp:157`:
the stretcher's pitch is always `pitch + 12*log2(rate / playRate)`, which cancels the speed; `preservePitch` is only looked
at to choose the path (`disk.cpp:110`).
Acceptance: with Keep pitch off the pitch heard is that of the speed plus the event's Pitch, forward and reversed.

**D3. Q in the note editor ignores the toolbar's Strength and Swing.**
Run (`probeW`): Strength 50 %, grid 1/4, note at 1.2 quarter notes: Q on the part in the arrangement gives 1.1, Q in the
note editor gives 1.0. Swing by reading. `src/ui/editors/note_view.cpp:25-33` takes strength and swing from a `quantize`
object in the MIDI part that nothing in `src/` writes (defaults 1 and 0); the toolbar sets `ArrangeState::quantStrength`
and `swing` (`src/ui/shell/bars.cpp:235-236`).
Acceptance: the same Strength and Swing move a note to the same place in both.

**D4. X on two events that start together depends on their order in the file.** (from round 25 D4)
Run (`probeW`): events 0-4 s and 0-1 s on one track, both selected, X. Short one first in the track's list: the long one
gets a fade-in and the short one a fade-out (both "auto", so by `engine/core/build.cpp` the engine makes them as long as the
overlap, about 1 s). Long one first: the message, nothing changed. `src/ui/arrange/ops.cpp:488-498` sorts by start only, so
with equal starts the shorter event is not seen as lying inside.
Acceptance: the shorter of two events with one start is treated as contained, whatever the order.

**D5. With events of a Sound track and a Tape track selected, Pitch is written to the Tape event, where it is silent.**
Run (`probeW`): both selected, box enabled, set 5: both takes get `pitchSemis` 5. The box's state follows only the one
event the inspector shows (`src/ui/shell/inspector.cpp:388-397`), the value goes to all.
Acceptance: the value goes only to events that can sound it (or the box says that some cannot).

**D6. "Groove from the selected events" finds no attacks in an audio part.** (low, from F71)
Run (`probeW`): two beat events merged with G, part selected: "Select an event with notes or attacks to take the groove
from". `src/ui/arrange/state.cpp:336` asks for the hits of the part's own file, and it has none; `toTransient` expands
parts (`state.cpp:412`).
Acceptance: the events inside a part give their attacks to the groove.

## Part B. New differences

The manual pages were opened with WebFetch, which returns a condensed text. None of the six is under Missing, Untested or
out of scope in PARITY.md, and none was found under "New differences" of rounds 1 to 25 (U77 is about the Range tool only; round 3 U7 added the
double-click to the arrow).

### Functional

#### F76. The automation mode cannot be set from the keyboard, nor for several tracks at once
**Reference.** MANUAL/Automation_Topics/Automation_Modes.htm: J puts the selected tracks in Read and K in Touch.
**OpenStudio.** Run: the only commands about automation are show, remove all and "automation follows events", so no key
command, macro or Find-a-command entry sets a mode. With two tracks selected, the inspector's "Automation: Touch" changes
one (TOUCH / READ). The menus of the track column and the console also act on one channel
(`src/ui/arrange/tracklist.cpp:525-532`, `src/ui/mixer/mixer.cpp:1335-1340`).
**Impact.** Arming a set of faders for an automation pass is a click or two per track.
**Acceptance.** Commands Off, Read, Touch, Latch, Write for the selected tracks, assignable to keys (J is taken here by
"Go to marker number").

#### F77. A track cannot play an external MIDI instrument
**Reference.** MANUAL/Recording_Topics/Instrument_Tracks.htm: a track has an output selector and can trigger an instrument
in the session or an external one.
**OpenStudio.** Run: the output list of an instrument track is Main, Parent, None. Code: the engine sends to a MIDI port
only clock and time code (`engine/core/process.cpp:712-722`, `engine/core/disk.cpp:291-292`, `engine.cpp:358-359`).
**Impact.** A hardware synth or drum module cannot be sequenced at all; recording from its keyboard works, playing back to
it does not.
**Acceptance.** A MIDI port and channel as output of an instrument track: parts and live keys go there, notes and pedal are
released on stop, saved with the session. Likely more than two hours, because the notes must be sent in time.

#### F78. Note ends cannot be quantized, and there is no quantize range
**Reference.** MANUAL/Editing_Topics/The_Grid.htm: the quantize panel has Start, End (note ends of instrument parts),
Velocity and Range (what is further from the grid than this is left alone).
**OpenStudio.** Code: the note quantizer already does both (`src/ui/editors/midi_ops.cpp:145` and `:150`) but nothing writes
`rangeQn` or `quantizeEnd` (searched `src/` and `tests/`); the toolbar has grid, Strength, Swing and Groove
(`src/ui/shell/bars.cpp:222-240`); the arrangement's quantize has neither (`src/ui/arrange/ops.cpp:583-665`). Not run.
**Impact.** Tidying note lengths after playing needs hand editing, and loose notes that were meant cannot be spared.
**Acceptance.** An "Ends" switch and a "Range" value next to Strength, used by Q in the arrangement and in the note editor.

### UI

#### U76. No zoom by drawing a box
**Reference.** MANUAL/Editing_Topics/Navigating_With_Zoom.htm: holding Alt+Shift and drawing a selection in the arrangement
zooms to it; Alt+Shift and a click there goes back.
**OpenStudio.** Run (`probeW`): an Alt+Shift box in empty space leaves the zoom as it was (it selects, as any box there:
`src/ui/arrange/canvas.cpp:664-669`). Zoom exists by the ruler, the wheel and the commands to selection, loop and whole song.
**Impact.** Going into one spot takes several wheel turns and a scroll.
**Acceptance.** An Alt+Shift drag zooms to the box drawn, across and down. (Going back is zoom history, already Missing.)

#### U77. A double-click with the Range tool does not split
**Reference.** MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm: with the Range tool a double-click splits the event at
that point, and on a selected range it splits at its borders.
**OpenStudio.** Run (`probeW`): with the Range tool (2) a double-click leaves one event; with the arrow selecting ranges in
the upper half (Shift+1) the same double-click gives two. `src/ui/arrange/canvas.cpp:1160` asks for the tool to be the
arrow; by reading the Range tool falls through to opening the editor (`:1167`).
**Impact.** The quickest cut while cleaning a take works with one way of selecting ranges and not with the other.
**Acceptance.** The same double-click behaviour with the Range tool.

#### U78. The pool does not show which file a clicked event uses
**Reference.** MANUAL/The_Browser_Topics/Pool_Tab.htm: "Auto Select" highlights the file when its audio event is clicked in
the arrangement.
**OpenStudio.** Run (`probeW`): event selected, nothing selected in the pool. `src/ui/shell/browser.cpp:518-535` fills the
pool and nothing connects it to the selection (the other direction, "Select the events that use it", exists, `:259`).
**Impact.** To rename, locate or show the file of an event one searches the list by name.
**Acceptance.** Selecting an audio event selects its file in the pool (without switching the browser tab).

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Recording: "opening the last session at start" | Hides a waiting recovery copy (D1) |
| Arrange: "a timestretch mode for each audio track" | Pitch is written to Tape events from a mixed selection (D5) |
| Arrange: "quantizing to the groove of another event" | Nothing from an audio part (D6) |
| Missing | Add: automation mode commands, MIDI output to external instruments, quantize ends and range (also quintuplet and septuplet grids, `commands.cpp:216-217`), zoom by a drawn box, Range-tool double-click, pool auto select, until built |

## Not checked
- Real audio and MIDI devices, VST3 plug-ins, a visible window, other languages.
- Held keys: two physical devices, punch.
- Reversed events: bend markers, loops, trims, fades, events shorter than a block, export against playback, freeze, bounce,
  varispeed, old session files: code only or not at all.
- Seams: locked events, layers, parts, several tracks, equal ends: code only.
- Narrow windows: the detached console, meter mode texts.
- Sections from time-based markers and two markers in one place, click samples, instrument list with several or
  multi-output instruments, a `.song` as last session, a file on the command line: code only or not at all.

## Outcome (2026-12-28)

The six defects and the six differences were checked in the code and all held; the manual pages were not opened a second
time. All are done and tested (`testRound26` in `tests/arrange_test.cpp`, run as `arrange_test round26`) without a sound
card or MIDI devices. The tests of the six defects were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | A session that a crash left behind opens the start page, whatever the option says. |
| D2 | Without "Keep pitch" the pitch of the event is added to that of the speed, forwards and backwards. |
| D3, F78 | Strength, swing, range and note ends are one set of values for the arrangement and the note editor. Range and "Note ends too" are in the menu of the Groove button. |
| D4 | Of two events that start together, the longer one holds the other: no crossfade between them. |
| D5 | The Pitch box leaves out the events that stretch like tape. It does not say how many it left out. |
| D6 | The groove of an audio part comes from the events in it. |
| F76 | Commands for the six automation modes (put in the Track menu in round 27: this said so before it was true), for all selected tracks. Read is Shift+J and Touch is K; the others have no key. |
| F77 | "MIDI to" in the inspector: a port and a channel for an instrument track. No bank or program, no delay of its own; its audio comes back on another track. Not tried with a real device. |
| U76 | Alt+Shift and drag on an empty part of the arrangement. On an event these keys still drag a copy. No way back to the zoom before. |
| U77 | A double click splits with the range tool too. |
| U78 | Selecting one audio event selects its file in the pool, without opening the tab. |

Also from part A: Esc in the larger panner drops a half-typed number. And the toolbar now drops the drawing shape and the
names of its boxes in narrow windows, for the wider font of Windows (see round 25).
