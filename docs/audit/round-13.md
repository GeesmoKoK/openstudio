# Audit, round 13

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round13` (after the round 12 fixes); all 59 ctest entries passed. "Run" means a probe of mine
(`tests/probe.cpp`, target added at the end of the copy's `CMakeLists.txt`; it includes `arrange_test.cpp` for its
helpers: commands, synthetic clicks, offline engine and renders, sandboxed HOME in `tmp/home`). The probe was rewritten
between batches, so the file holds the last batches only. "Test" means a test of the project. "Code" means reading only.
Line numbers are those of the copy, under `src/ui/`.

## Part A. Round 12 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 bounce on a disabled track or with a soloed layer | met | Test for audio. Run: MIDI part on a disabled instrument track prints an audible track (level 0.116, as when enabled). |
| D2 ripple cut and paste keeps the takes | **partly** | Test. Run: events of two audio tracks pasted with another track chosen keep their takes. A locked event in the selection loses them (D1). |
| D3 recording ends the layer solo | met | Test only. |
| D4 nothing on a disabled track | met | Test only. |
| D5 cursor follows notes and events | met | Test; run for the dragged event, which the Outcome left untested. |
| D6 loop waits for the end of playback | **partly** | Test. Run: it then overwrites a loop set by hand meanwhile (D5). |
| F34 "use all" keeps the comp | **partly** | Test. Run: taking the kept comp back doubles the level at its crossfade (D3); with a locked event both sound (D4). |
| F35 other take in place | **partly** | Test. Run: edits and whole events are lost (D2), groups are broken (D6). |
| F36 bring the mix into the session | **partly** | Test for WAV. Run: WAV 44.1, WAV mono, AIFF, MP3, MP3 mono 44.1 and Ogg come back muted and in place; M4A fails (D7). |
| U34 Ctrl+Space | met | Test; run in the note editor, which the Outcome left untested. |
| U35 listening to a layer | **partly** | Test. Run: the empty part of a layer does nothing (D8). |
| U36 Ctrl+click on Solo | met | Test. Run: delete a remembered track, bring back, undo twice. |

### Defects, worst first

**D1. Ripple Cut and Paste loses takes when a locked event is in the selection.** Run: Ripple on, layers follow events,
events a, b, c (c locked), takes ta, tb, tc. Select a and c, Ctrl+X, cursor at 16, Ctrl+V: a arrives at 16 with **no
take**; ta is nowhere in the session. The locked event is copied to the clipboard but not removed, so `arrange/commands.cpp:257`
finds its id still in the session, takes this for an undone cut, and strips every take from the paste. A group with a
locked member goes the same way (code, not run).
Acceptance: the takes of each event that was really cut are pasted with it.

**D2. "Next / Previous take in its place" throws away what the event holds.** Run, MIDI: comp from Take 1, edit a note of
the comped part, Next take, Previous take: the edit is gone and no layer has it. Run, audio: comp from Take 1, delete the
Take 1 layer, Next take: the Take 1 audio is nowhere on the track, and Take 2 was skipped. Only Undo brings either back.
`arrange/ops.cpp:1719-1730` believes `extra.fromLayer`: any index in range means "a layer already has this", so
`keepInLayer` is not called, and `removeLayer` (`ops.cpp:1744`) does not renumber `fromLayer`. By the same path a slipped,
reversed or re-faded event is replaced without being kept (code). The Outcome states only that gain is not carried over.
Acceptance: whatever the event holds that no layer has is kept in one before swapping; deleting a layer does not leave
events pointing at another one.

**D3. Taking the kept comp back with "use all" doubles the level at its crossfades.** Run (clicks on "use all"): comp of
two events with a 1 s crossfade, peak over the seam 0.400; "use all" on the take; "use all" on "Comp 2": both events come
back with 5 ms fades, still overlapping, peak **0.800**. Their fade-in and fade-out lengths are gone too. The layer holds
the fades; `compFromLayer` overwrites them (`arrange/ops.cpp:1665`).
Acceptance: "use all" on a layer that keeps a comp gives the comp back as it was, fades included.

**D4. "use all" puts the take on top of a locked event.** Run: locked event (0.4) over a take (0.2), "use all": the take's
event is laid over the same span, the locked one stays, level 0.600. `eraseRange` skips locked events (`ops.cpp:348`) but
`compFromLayer` adds over them. Sweeping a comp over a locked event uses the same function (code).
Acceptance: nothing is added where a locked event is.

**D5. A loop set by hand during playback is overwritten on Stop.** Run: "Loop follows the selection" on, playing, click
an event at beats 4-8, then drag a loop 16-24 on the ruler, Stop: the loop is 4-8. `arrange/state.cpp:705` leaves
`loopDue_` set and `:678` applies it whatever happened to the loop since. A typed loop or Shift+click on a layer takes
the same path (code).
Acceptance: a loop set after the selection wins.

**D6. Swapping takes drops the event from its group.** Run: two tracks, comped events grouped, "Next take in its place":
both events change, neither has a group any more, and selecting one selects one. The layer copy carries no `groupId`
(`ops.cpp:1654-1668`).
Acceptance: the event that takes the place keeps the group of the one it replaces.

**D7. M4A mix cannot be brought back.** Run: format M4A, box ticked: "Exported 1 file(s)" then "Could not import: ...
unsupported format". The engine does not decode M4A, and the box stays enabled (`shell/dialogs.cpp:555-559`, `:691`).
Acceptance: the mix arrives (decoded through the same `ffmpeg`), or the box is disabled for M4A.

**D8 (minor). Only the takes on a layer row answer, not the row.** Run: Shift+click on a layer past its take: no solo, no
loop. Plain click there on a soloed layer: nothing plays. `arrange/canvas.cpp:613` handles "no event" before the layer
cases at `:621`.
Acceptance: Shift+click and click on a soloed layer work anywhere on the row.

## Part B. New differences

### Functional

#### F37. Automation points can only be moved one at a time
**Reference.** A box dragged in the lane selects several points, which then move together; Alt+click selects all from that
point on. MANUAL/Automation_Topics/Editing_Automation_Envelopes.htm
**OpenStudio.** Run: a drag across a lane around three points adds a new point and drags that one; the three stay. One
index is kept (`point_`, `arrange/canvas.cpp:586-600`, move at `:954`). No point selection exists.
**Impact.** Shifting a ride already written (a chorus 1 dB up, a fade one bar later) means moving each point.
**Acceptance.** Box and Alt+click select points; dragging one moves all, values relative; Delete removes them; one undo step.

#### F38. Markers cannot be copied or pasted, and Cut just deletes
**Reference.** A selected marker takes the usual Cut, Copy, Paste (at the cursor) and Delete.
MANUAL/Mixing_Topics/Using_the_Marker_Track.htm
**OpenStudio.** Run: select a marker, Ctrl+C, cursor to 16, Ctrl+V: still one marker. Ctrl+X: it is deleted; Ctrl+V: it
does not come back. `copy` handles events and ranges only (`arrange/commands.cpp:205`), while `removeOr(true)` (`:210`)
deletes the selected marker.
**Impact.** Ctrl+X, the way to move a marker to the cursor, destroys it and its name.
**Acceptance.** Ctrl+C, X, V work on a selected marker; the paste lands at the cursor with name and stop flag.

#### F39. An event cannot be dragged to the browser to make a file
**Reference.** Dragging an audio event onto a browser folder exports it (with or without inserts); an instrument part
becomes a loop or MIDI file. MANUAL/The_Browser_Topics/Files_Tab.htm
**OpenStudio.** Code: the arrangement starts no system drag (no `QDrag`, `startDrag` in `ui/`), and `shell/browser.cpp`
accepts no drop (no `setAcceptDrops`, `dropEvent`; only the window, the inspector, the mixer and the arrangement do).
**Impact.** Keeping a good phrase or part as a file for another session takes a bounce and a hunt in the media folder,
or a whole export.
**Acceptance.** Dragging an event onto a folder of the Files tab writes a WAV (audio) or a MIDI file (part) there.

### UI

#### U37. An automation point has no context menu
**Reference.** Right-click on a point opens a menu where its value can be typed and the point deleted.
MANUAL/Automation_Topics/Editing_Automation_Envelopes.htm
**OpenStudio.** Run: right-click on a point gives the menu of the empty arrangement (tools, Paste, Add tracks...).
`Canvas::contextMenuEvent` (`arrange/canvas.cpp:1097`) has no automation row case.
**Impact.** An exact level (-3 dB) has to be found by dragging.
**Acceptance.** Right-click on a point: "Value..." (in the parameter's unit) and "Delete".

#### U38. Double-click on a note does not delete it
**Reference.** With the arrow tool, double-click on empty space draws a note and double-click on a note deletes it.
MANUAL/Editing_Topics/Note%20Editor.htm
**OpenStudio.** Run: double-click on a note: unchanged. Drawing on empty space exists (code). `editors/note_view.cpp:461-464` acts only
where `hit` is empty.
**Impact.** The same gesture both ways is how wrong notes are cleared without changing tool.
**Acceptance.** Arrow tool, double-click on a note removes it, one undo step.

#### U39. Velocity cannot be dragged on the note itself
**Reference.** Alt+Ctrl and a vertical drag on a note edits its velocity (also the upper part of a note when zoomed in).
MANUAL/Editing_Topics/Note%20Editor.htm
**OpenStudio.** Run: Alt+Ctrl drag 60 px up on a note leaves velocity 80 (a plain drag at the same spot moves it).
`editors/note_view.cpp:336` knows only Left, Right, Copy, Move; velocity is dragged only in the lane (`:491`).
**Impact.** With a chord, the lane's bars sit on top of each other; the note under the pointer is the direct handle.
**Acceptance.** Alt+Ctrl drag changes the velocity of the note, or of the selection, and shows the value.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Tested: "layers following their events" | Takes lost by ripple cut with a locked event (D1). |
| Tested: "keeping the comp when a whole layer is used" | It does not come back intact (D3, D4). |
| Tested: "other takes in place with Alt+wheel" | Loses edits, lanes and groups (D2, D6). |
| Tested: "loop ... following the selection" | Overwrites a later loop (D5). |
| Missing | Lacks: moving several automation points (F37), marker copy and paste (F38), export by dragging to the browser (F39), point menu (U37), double-click delete of a note (U38), velocity drag on the note (U39). |

The Tested and Missing tables were not checked line by line against the tests.

## Not checked
A sound card or a visible window; VST3; MIDI hardware. D3 and D4 of round 12 beyond their tests (no own probe of MIDI
recording with a soloed layer or of arm and solo on disabled tracks). Shared copies with ripple cut; waiting takes in
"(moved)" layers with swap or "use all"; folders. Saving to disk and reopening was not probed by me. The manual page on
comping was not reopened; D8 rests on its summary in round 12. F39 is from reading only.

## Outcome (2026-12-27)

The eight defects and the six differences were checked in the code; the manual pages were not opened a second time. All are
done and tested (`testRound13` in `tests/arrange_test.cpp`, run as `arrange_test round13`). The tests of D4 and D5 were
also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | A locked event in the cut no longer passes for an undone cut: the others keep their takes. |
| D2 | Before a swap, an event that no layer holds as it is goes to a new layer, whatever layer it came from. Its fades stay in the place and do not count. Deleting a layer renumbers where events came from. A changed gain or name also counts, so the layer "Comp n" appears after such edits. |
| D3 | A layer gives its own fades back where its events are not cut; only cut edges get the 5 ms ones. |
| D4 | Nothing is laid over a locked event: the take goes around it, in sweeps too. |
| D5 | A loop changed after the selection stays when playback ends. |
| D6 | The event that takes the place keeps the group. |
| D7 | M4A and AAC are decoded with `ffmpeg` when it is installed, in any import. Tested on Linux only where `ffmpeg` is there. The browser still does not list them. |
| D8 | Shift+click, and a click on a layer heard alone, work anywhere on the row. |
| F37 | A box dragged off the line, or Alt+click on a point (all from there on), selects points; they move together with their shape, between their neighbours; Delete removes them. A click off the line still adds a point; dragging from there no longer does. |
| F38 | Cut, copy and paste of the selected marker, with name and stop flag. |
| F39 | Events dropped on a folder of the Files tab: one 32-bit WAV per audio event, before the channel and its inserts; one MIDI file per part, from its first beat, at the tempo it has there. Existing files are never replaced. Not offered with the inserts printed. The drag was tested with a stand-in for the folder under the pointer, and the browser's answer apart from it. |
| U37 | Right-click on a point: "Value..." (dB, L/R or a number, for all selected) and "Delete". |
| U38 | Double-click on a note with the arrow deletes it. |
| U39 | Alt+Ctrl and a vertical drag on a note: velocity of the selection, with the value shown. The upper part of a note as a handle was left out. |
