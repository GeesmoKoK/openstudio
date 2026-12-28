# Audit, round 27

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round27`, build `build-audit`; 72 of 72 ctest entries passed (without `rtmidi`).
"Run" means a probe of mine: `tests/probe27.cpp` (a copy of `arrange_test.cpp` with parts `probeA` to `probeG`, built with
`tmp/buildU.sh probe27 <part>`, offscreen, "null" audio driver and a fake MIDI driver), or `openstudio --screenshot`.
"Test" means the copy's own tests; "Code" means reading only. Line numbers are those of the copy.

## Part A. Round 26 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 a crash copy is offered whatever the start | Partly: not with a file on the command line (D5) | Test, Run |
| D2 pitch without "Keep pitch" | Met | Test, Code (`disk.cpp:111,157`, rate of the file included) |
| D3, F78 one set of Quantize values | Met in what was looked at | Test, Code |
| D4 two events that start together | Met | Test, Code (`ops.cpp:487-499`) |
| D5 Pitch box and Tape events | Met | Test, Code |
| D6 groove of an audio part | Met | Test, Code |
| F76 automation mode commands | Met | Test, Code |
| F77 "MIDI to" | Partly (D2, D3, D4, D7) | Test, Run |
| U76 zoom to a box | Partly (D6) | Test, Run |
| U77 double click of the range tool | Met | Test |
| U78 pool shows the file | Met | Test, Code |
| Esc in the larger panner | Met | Test |

The six round 26 items with a D number hold in their own test cases. MIDI to: a note held is released on stop, on change of
port, when the track is deleted and no other track uses the port, and when a document without that port is loaded (Run).
Offline export sends nothing, as the render engine has no MIDI driver (Code).

### Defects, worst first

**D1. The right-click menu of a note is eight blank lines that do nothing.** (not a round 26 fix; met while testing D3)
Run (`probeD`): note editor, right click on a note: the menu has 8 actions, all with empty text. It asks for
`editor.quantize`, `editor.legato`, `editor.join`, `editor.duplicate`, `editor.mute`, `editor.transpose.octaveUp`,
`editor.transpose.octaveDown`, `editor.delete` (`src/ui/editors/note_view.cpp:573-580`); the commands are registered as
`note.*` (`note.octave.up` and `.down`; `src/ui/editors/editors.cpp:328-413`).
Acceptance: the eight entries have their names and keys and do what they say.

**D2. Deleting a track that shares a MIDI port leaves its note sounding for good.** (F77)
Run (`probeA`): tracks A and B to `out:Synth`, channels 1 and 2, both holding a note, playing. Delete B: nothing is sent.
Stop: only A's note off (`80 60`); `81 72` is never sent (it comes only if the deletion is undone and the song played).
`engine/core/process.cpp:944-949` silences only ports that no remaining track uses, and the panic of a stop knows only the
tracks still there. By reading, the same holds for loading a session with a track on that port.
Acceptance: a track that goes away lets go of its own keys and pedal, whoever else uses the port.

**D3. Mute or solo cuts the other tracks that play to the same port, the soloed one included.** (F77)
Run (`probeA`): same two tracks. Mute B: pedal up and all notes off (`b0 123`, `b1 123`) on all 16 channels, so A's held
note stops and is not sent again. Solo A: the same, and it is A that the user wanted to hear.
`process.cpp:732-733` (`silenceOut` of the whole port; the comment there names the limit, the round 26 outcome does not).
The normal use of a multitimbral module is one port and several channels.
Acceptance: only the notes and pedals of the track that falls silent are released.

**D4. A track muted by its folder, by its VCA or by a mute lane goes on playing the outside instrument.** (F77)
Run (`probeE`, `probeB`): with the built-in synth, a muted VCA or folder gives peak 0.000 (0.167 open). With "MIDI to", note
ons are sent in a muted folder, under a muted VCA and with the mute lane at "muted" (4 of 4 notes in each). `process.cpp:730`
looks only at the track's own mute switch and at solo.
Acceptance: whatever silences the built-in instrument of a track also keeps note ons from its port.

**D5. A session opened from the command line (double click in the file manager) says nothing of a crash copy.** (round 26 D1)
Run (`openstudio --screenshot`): a recovery file of a dead process. Without argument the start page offers it; with the
session file as argument the arrangement opens and nothing is shown. `src/main.cpp:41-42` calls `begin()`, where the offer
is (`src/ui/shell/main_window.cpp:243`), only without arguments. The user then works on the older save of the very file.
Acceptance: a waiting recovery copy is offered on a start with a file too.

**D6. A zoom box drawn under the last track resizes every track.** (U76)
Run (`probeC`): four tracks 76 px high, Alt+Shift and a box wholly below them: the zoom goes to beats 4-8 (right) and all
tracks become 160 px. `src/ui/arrange/canvas.cpp:1104` takes `rowAt` = -1 (no row) as row 0 and as the last row.
On an automation lane the same keys do not zoom: they bend the curve (`canvas.cpp:630`; Run: a segment went to
tension -1). The round 26 limit names events only.
Acceptance: a box over no track leaves the heights; on an automation lane it zooms or does nothing.

**D7. The outside instrument is driven without the plug-in delay, so its recorded return lands early.** (F77, low)
Run (`probeB`): a linear phase EQ on Main (engine latency 2304 samples) does not move the first note on (about 10 ms
after Play, as without). Code: the click is delayed by that latency (`process.cpp:907,713`), MIDI to a port is not
(`process.cpp:943,720`), while a take from a hardware input is shifted back by it (`engine/core/record.cpp:80-86`). By that
arithmetic the return is placed 48 ms early. Not measured with a loopback.
Acceptance: note times to a port include the plug-in latency, as the click does.

## Part B. New differences

The manual pages were downloaded and their text read. None of the six is under Missing, Untested or out of scope in
PARITY.md, and none was found under "New differences" of rounds 1 to 25 or among the differences of round 26.

### Functional

#### F79. The Range tool cannot trim automation
**Reference.** MANUAL/Automation_Topics/Editing_Automation_Envelopes.htm, "Range Tool": after selecting a range on the
automation, or over one segment, dragging in the upper half raises or lowers those values.
**OpenStudio.** Run (`probeF`): range over beats 4-12 of a volume lane, drag down inside it: the four points are unchanged.
The Range tool on a lane goes to plain range selection (`canvas.cpp:625`); no trim of points in a range was found.
**Impact.** "This chorus 2 dB down" on written automation means boxing points and adding points at both borders by hand.
**Acceptance.** Dragging a range (or a segment) on a lane moves its values, adding the border points, one undo step.

#### F80. An off-grid event moves in time when dragged to another track
**Reference.** MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm, "Move an Event": dragging up or down to another track,
the position is held within an automatic snapping range; Shift defeats it.
**OpenStudio.** Run (`probeG`): snap on, grid 1/4, a part starting at beat 1.3 dragged straight down: it lands on 1.0 (with
0 or 3 px of sideways drift) or 2.0 (8 px). `canvas.cpp:782` snaps the start whatever the horizontal distance.
Turning on relative snap or snap off avoids it.
**Impact.** Moving a recorded take to another track silently shifts it against the song.
**Acceptance.** A drag that stays within a few pixels sideways keeps the start exactly; a clear sideways drag snaps.

#### F81. Muted events cannot be selected together
**Reference.** MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm, "Select Muted Events": Edit/Select has a command for it,
used to delete unwanted material at once.
**OpenStudio.** Code: the selection commands are all, none, events on track, from cursor to end
(`src/ui/arrange/commands.cpp:235-238`, menu `main_window.cpp:645`); searched `selectMuted`, "Muted events" in `src/ui`.
**Impact.** After muting bad takes and noises while editing, each has to be found and clicked to clean up.
**Acceptance.** "Select muted events" in Edit, assignable to a key.

### UI

#### U79. No axis lock and no fine drag for automation points
**Reference.** MANUAL/Automation_Topics/Editing_Automation_Envelopes.htm: Ctrl while dragging a point locks time or value,
Shift moves it more slowly than the mouse for fine values.
**OpenStudio.** Run (`probeF`): the same drag (45 px right, 12 down) gives 7.25 / 0.47 plain, 7.25 / 0.47 with Ctrl, and
7.125 / 0.47 with Shift (only the snap goes). `canvas.cpp:999` (`autoApply`) reads Shift as "no snap", and no Ctrl.
**Impact.** Changing a level without moving its time, or by a fraction of a dB, needs the typed value.
**Acceptance.** Ctrl keeps the axis not mainly dragged; Shift moves the value by a fraction of the mouse travel.

#### U80. Several tracks cannot be selected from the keyboard
**Reference.** MANUAL/Arranging_Topics/Duplicating_Tracks.htm: Shift with Up or Down selects the neighbouring tracks too.
**OpenStudio.** Run (`probeF`): Up and Down move a single selection (`commands.cpp:673-682`); Shift+Down is "Transpose down"
for events and "Down an octave" for notes, and with a track selected one stays selected.
**Impact.** Mute, solo, arm, grouping or automation mode for neighbouring tracks needs the mouse.
**Acceptance.** Commands that extend the track selection up and down, on Shift+Up/Down when no event is selected.

#### U81. The Ctrl tool is not shown on the toolbar and `1` does not cycle it
**Reference.** MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm, "Alternative Tool": chosen from a menu under the Arrow
button or by pressing 1 repeatedly, the current one marked on the tool buttons; Bend is among the choices.
**OpenStudio.** Code: chosen only in the menu bar's "Second mouse tool" submenu (`main_window.cpp:659`); the toolbar buttons
are plain (`src/ui/shell/bars.cpp:204-205`); 1 only selects the arrow (`commands.cpp:198-200`, `app_context.h:48`); no Bend
(`commands.cpp:201-202`).
**Impact.** One cannot see what Ctrl will do, and changing it between splitting and erasing is a trip to the menus.
**Acceptance.** The current second tool is marked on its button; the Arrow button (menu or repeated 1) changes it.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Editors: "note and audio editing" | The note's context menu is dead (D1) |
| Hardware control: "an instrument track that plays an external instrument" | Stuck and cut notes on a shared port, folder/VCA/lane mute ignored, no plug-in delay (D2-D4, D7) |
| Arrange: "zooming to a box drawn with Alt+Shift" | Resizes all tracks when drawn under them (D6) |
| Recording: "opening the last session at start" / crash recovery | No offer with a file on the command line (D5) |
| Missing | Add: trimming automation by range, holding the time when dragging across tracks, select muted events, lock and fine drag of automation points, track multi-selection by keyboard, second tool on the toolbar, until built |

## Not checked
- Real audio and MIDI devices, VST3 plug-ins, a visible window, other languages.
- MIDI to: port equal to the clock port, a full ring, messages still waiting when the driver is stopped or the clock port
  changed (by reading, `flushMidiOut(INT64_MAX)` sends them at once), ports not connected, loop wrap and seek (code only),
  freeze of such a track, program change and bend.
- Quantize: adaptive grid in the note editor, groups, triplet and dotted grids, looped or trimmed parts: code only or not at all.
- Pitch: varispeed, tempo-following events, export against playback, old sessions: code only.
- `seams` with three events, Pitch box over groups, parts and layers, groove of reversed or stretched parts: not run.
- Automation mode commands on folders, VCAs, while playing; pool selection while renaming; toolbar in narrow windows with
  keyboard focus; zoom box with closed folders and Esc.

## Outcome (2026-12-28)

The seven defects and the six differences were checked in the code and all held; the manual pages were not opened a second
time. All are done and tested (`testRound27` in `tests/arrange_test.cpp`, run as `arrange_test round27`) without a sound
card or MIDI devices. The tests of the seven defects were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | The menu of a note has its eight entries again. |
| D2, D3 | Each track keeps count of the keys and pedals it holds outside, and lets go of those only. Two tracks on the same port and channel holding the same key still share it. |
| D4 | The switch, the mute lane, VCAs and whatever the track plays through count. A fader at the bottom does not. |
| D5 | The start page opens over the session that was given when a crash copy waits, with "Back to the open session". |
| D6 | A box over no track zooms in time only; on automation lanes it zooms too. |
| D7 | Notes, clock and time code to a port wait for the delay of the plug-ins. Recording the return was not measured. |
| F79 | With the range tool, dragging in the upper half of a lane inside the range raises or lowers its values; Shift does it finely. In the lower half the range moves, as before. Without a range nothing changes: one segment alone cannot be dragged. |
| F80 | Less than 10 points sideways keeps the time when the event goes to another track. |
| F81 | "Select muted events" in the Edit menu, without a key. Events on layers are left out. |
| U79 | Ctrl keeps to the axis dragged most; Shift moves a tenth of the way of the mouse, without snap. |
| U80 | Shift+Up and Down with no event selected, and two commands of their own. |
| U81 | The arrow button has a menu for the tool that Ctrl borrows, Bend included, and that tool has a mark. `1` does not cycle it: a macro that asks for the arrow would change it unseen. There is a command for it without a key. |

Found on the way:
- A fault of round 26: when a driver asked for several blocks at once, MIDI messages could be sent out of order (a key let
  go before it was played). It showed as a rare failure of `round20`, here and on macOS. A test with such a driver had 135
  of 139 messages out of order before the fix and none after it.
- The automation modes of round 26 were commands only; now they are in the Track menu.
- Transposing events leaves out those that stretch like tape, as the Pitch box does.
