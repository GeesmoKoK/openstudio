# Audit, round 12

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round12` (after the round 11 fixes); all 58 ctest entries passed. "Run" means a probe of mine
(`tests/probe.cpp`, `tests/probe2.cpp`, targets added at the end of the copy's `CMakeLists.txt`: commands, synthetic
clicks, offline engine and renders, sandboxed HOME in `tmp/home`). "Test" means a test of the project. "Code" means
reading only. Line numbers are those of the copy, under `src/` unless said otherwise.

## Part A. Round 11 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 with ripple, takes go with a deleted event | **partly** | Test for delete. Run: ripple range cut and paste keeps them; ripple **Cut of an event** and Paste loses them (D2). |
| D2 a waiting take belongs to one event | met | Test only. |
| D3 room made in seconds | met | Test only. |
| D4 locked event stays on a range move | met | Test only. |
| D5 preview falls into step | met | Test only. |
| D6 stop marker with the loop on | met | Test only. |
| F31 layer solo | **partly** | Test for what is heard; run: saved and reopened. Bounce selection becomes silence (D1); a new take and a comp are not heard (D3). |
| F32 loop follows selection | **partly** | Test. Run: a nudge, a drag of the event and their undo leave the loop where the event was selected (the round 11 acceptance does not ask more). It also moves the loop during playback (D6). |
| F33 disable track | **partly** | Run: disabled bus, disabled source, key from a disabled bus, frozen then disabled then unfrozen, save and reopen all behave. Bounce selection destroys (D1); arm and solo still act (D4). |
| U31 pan in the header | met | Test only. |
| U32 mono | met | Test only. |
| U33 cursor follows selection | **partly** | Test for events. Run: a moved marker works; notes selected or nudged from the keyboard do not (D5). |

### Defects, worst first

**D1. "Bounce selection" replaces events with silence on a disabled track, or on a track with a soloed layer.** Run,
disabled: event of constant level, Track > Disable, select the event, Ctrl+B: the event is replaced by a new file with
peak 0.000; enabling the track plays nothing (only Undo helps). Run, layer solo: solo "Take 1", select a main-lane event,
Ctrl+B: the event is replaced by a silent one. Select the soloed take itself, Ctrl+B: the print is silent too.
`ui/arrange/state.cpp:521-522` sets the copies to `lane = -1` and keeps `lanes` and `extra.disabled` in the isolated
track; `engine/core/build.cpp:421` and `:424` then skip every one of them. MIDI parts take the same path (code): the part
is muted and a silent audio track appears.
Acceptance: Bounce selection renders the chosen events whatever is disabled or soloed on their track (or refuses with a
message, as Freeze does), and never writes silence over audible material.

**D2. Ripple Cut loses the takes under the event.** Run: Ripple on, "Layers follow events" on, events a 0-4 and b 4-8,
takes ta, tb in "Take 1". Select a, Ctrl+X, put the cursor at 8, Ctrl+V: a is at 8-12 with **no take**; ta is nowhere in
the session. With Ripple off ta stays where it was; a ripple range cut carries it. Regression of the round 11 D1 fix:
`ops.cpp:333` (`removeClips` drops the takes when rippling) is also the path of Cut (`ui/arrange/commands.cpp:262`),
and `ops::copyClips` (`ops.cpp:604`) puts no takes on the clipboard.
Acceptance: after ripple cut and paste of an event, its take is under it again; no take disappears from the session by
cutting and pasting.

**D3. While a layer is soloed, a new recording and a new comp are silent, and the track does not show it.** Run: solo
"Take 1" (old take at half level), arm, record with layers on: the new take lands on the main lane and in a new layer;
playback still gives the old take's level. Run: comping 0-2 from a layer while it is soloed changes the lane, not the
sound (here both equal the layer; anything on the main lane outside the range stays unheard). The main lane is drawn as
live: `ui/arrange/canvas.cpp` greys for mute and disabled only (`:204`). `engine/core/build.cpp:424`.
Acceptance: recording or comping onto the track ends the layer solo, or the main lane is visibly silenced while it lasts.

**D4. A disabled track can still be armed and soloed.** Run: disable, then Shift+R: the arm lights (`recArm=1`), Record
rolls, and nothing is recorded, with no message. Run: S on a disabled track silences the whole mix; disabling an already
soloed track leaves the solo on, with the same result. Run: Export stems lists a disabled track ticked (muted ones are
unticked) and writes a silent file. `ops.cpp:1035-1043` clears arm and monitor only at the moment of disabling;
`ui/arrange/commands.cpp:608-609`; `ui/shell/dialogs.cpp:566-570`.
Acceptance: arm, monitor and solo on a disabled track do nothing or say why; disabling releases its solo; stems leave it
unticked and say "(disabled)".

**D5. The cursor does not follow notes chosen or moved from the keyboard.** Run: "Cursor goes to what is selected" on,
note at beat 6, cursor at 0: select all notes, then Alt+Right: the cursor stays at 0. `toNotes` is called only from the
mouse press and drag end (`ui/editors/note_view.cpp:334`, `:459`). Run: nudging a selected event leaves the cursor at its
old start too. The manual says the cursor goes to any note selected or moved
(MANUAL/Editing_Topics/Common_Editing_Actions.htm).
Acceptance: selection and nudge from the keyboard move the cursor as the mouse does.

**D6. "Loop follows the selection" moves the loop during playback.** Run: playing at bar 1, click an event at beat 16:
the loop jumps to 16-24 while rolling. The manual says the function works only while the transport is stopped (same
page). `ui/arrange/state.cpp:696-708` has no `playing` test (the cursor half has one, `:699`).
Acceptance: during playback the loop stays; it follows the selection once stopped, or from the next selection.

## Part B. New differences

### Functional

#### F34. "use all" on a layer throws the comp away
**Reference.** Activate on a layer puts its content on the track, and what the track held moves to a new layer below.
MANUAL/Editing_Topics/Comping.htm
**OpenStudio.** Run: track comped from take 1 (0-4) and take 2 (4-8); click "use all" on Take 1: the track is take 1 0-8,
the number of layers is unchanged, the comp exists nowhere. `ops::compFromLayer` erases the range first (`ops.cpp:1644`),
called for the whole song at `ui/arrange/tracklist.cpp:260`.
**Impact.** One click on a small label loses the edit points, fades and gains of a comp; only Undo brings them back, and
two comps cannot be compared.
**Acceptance.** "use all" keeps what the track held in a new layer (unless a layer already holds exactly that), one undo
step.

#### F35. The take under a comped section cannot be swapped in place
**Reference.** Over a comped section, Alt+wheel (or G and D) switches to the next or previous take; the comped event's
menu also offers "Select Layer Content". MANUAL/Editing_Topics/Comping.htm
**OpenStudio.** Run: Alt+wheel over a comped event changes nothing (G merges, D duplicates). No command or menu entry:
searched `select take`, `selectTake`, `nextTake`, `activeTake =` in `ui/`; `Canvas::wheelEvent` (`canvas.cpp:1094`)
handles Ctrl and Shift only. The events already carry the layer they came from (`extra.fromLayer`).
**Impact.** Trying the other takes on one phrase means expanding layers and sweeping the same range again by hand.
**Acceptance.** Over a comped event, a gesture or menu puts the same stretch of the next layer in its place, keeping
start, end and fades.

#### F36. The mix cannot be brought back into the session on export
**Reference.** Export Mixdown has an "Import to Track" option that adds the finished mix as a new track.
MANUAL/Mixing_Topics/Mixing_Down.htm
**OpenStudio.** `createExport` (`ui/shell/dialogs.cpp:525-688`) has no such box, and on completion only shows a message.
Code (searched `import`, `addSource` in that function).
**Impact.** Checking a print against the session means finding the file and dragging it in at the right place.
**Acceptance.** A box in Export mix: after a successful export, an audio track with the file at the start of the range,
muted so that it is not doubled.

### UI

#### U34. No "locate to mouse cursor"
**Reference.** Ctrl+Space moves the playback position to where the mouse pointer is, without clicking the timeline.
MANUAL/Editing_Topics/Common_Editing_Actions.htm
**OpenStudio.** No such command: none in the registry binds Ctrl+Space; searched `Ctrl+Space`, `locate`, `mouseCursor`.
Code.
**Impact.** Auditioning an edit means a trip to the ruler, or an empty-space click that also drops the selection.
**Acceptance.** Ctrl+Space over the arrangement or editor sets the position under the pointer, playing or stopped.

#### U35. A layer cannot be auditioned from the layer itself
**Reference.** While a layer is soloed, a click on it plays from that point; Shift+click solos the layer and loops the
selected range, or the whole layer. MANUAL/Editing_Topics/Comping.htm
**OpenStudio.** Any plain or Shift press on a layer row starts comping, and a click takes the whole event
(`canvas.cpp:619`, `:1028`). Run: Shift+click on a soloed layer over a comp: no loop, no playback, and the comp on the
track was **overwritten** by that take.
**Impact.** The gesture meant to listen changes the edit, and each audition takes solo, loop and play separately.
**Acceptance.** Shift+click on a layer solos it and loops, without touching the track; on a soloed layer a plain click
plays from there.

#### U36. Ctrl+click on a Solo button does not clear the solos and bring them back
**Reference.** Ctrl-click on a Solo button clears all solos; Ctrl-click again restores them.
MANUAL/Mixing_Topics/The_Console.htm
**OpenStudio.** Run (track header): with A soloed, Ctrl+click on B's S solos B as well. There is "Clear all solos"
(Ctrl+Alt+S, "Clear S") with no way back but Undo; no modifier handling on the mixer button (code).
**Impact.** Flipping between the soloed set and the full mix, constant while mixing, means soloing each track again.
**Acceptance.** Ctrl+click on any Solo clears all and remembers; the next one restores the set.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Tested: "bounce", "disabling tracks", "one layer on its own" | Bounce selection is silent with either (D1). |
| Tested: "layers following their events ... a take ... goes only with its event" | Lost by ripple cut (D2). |
| Untested: "Cursor going to selected or moved notes and to a moved marker" | Marker works (run); notes from the keyboard do not (D5). |
| Missing | Lacks: keeping the comp on "use all" (F34), take switching on a comp (F35), import of the export (F36), locate to mouse (U34), audition on layers (U35), solo clear and restore (U36). |

The Tested and Missing tables were not checked line by line against the tests.

## Not checked
A sound card or a visible window; VST3 (including state kept by disabling); MIDI hardware. D2 to D6 and U31, U32 of
round 11 beyond their tests (no own probe for preview wrap, stop markers, tempo cases). Folders with the disabled state
beyond the project's test. Merge (G) with a soloed layer or a disabled track. D1 above for MIDI parts (code). The
arrange view and record mode pages of the manual came back without their text and are not used.

## Outcome (2026-12-27)

The six defects and the six differences were checked in the code; the manual pages were not opened a second time. All are
done and tested (`testRound12` in `tests/arrange_test.cpp`, run as `arrange_test round12`; recording in its `record` part).
The tests of D1 and D3 were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | Bounce selection prints the chosen events, whatever layer is soloed and even if the track is disabled. Tested with audio; parts take the same path. |
| D2 | Cutting events with ripple puts their takes on the clipboard, and pasting brings them back, also more than once. After undoing the cut nothing is doubled. |
| D3 | A recording ends the layer solo (audio tested, MIDI not). Comping does not, so that one can go on listening; the main lane is drawn grey while it is not heard. |
| D4 | Arm, monitor and solo do nothing on a disabled track, and the arrangement says why. Disabling ends its solo, and a solo left in an older session silences nobody. Stems list it as "(disabled)", unticked. |
| D5 | The cursor follows notes and events selected or nudged from the keyboard, and events that were dragged (that last one not tested). |
| D6 | During playback the loop stays. What was selected meanwhile becomes the loop when playback ends. |
| F34 | "use all" keeps what the track had in a new layer "Comp n", unless a layer already holds just that. Locked events stay on the track. |
| F35 | Alt+wheel over an event, or "Next / Previous take in its place" (Event menu, context menu): the same stretch of the next layer that has it all, with the outer fades kept. Gain changes made on the comped event are not carried over. An event that is in no layer is kept in one first. |
| F36 | "Bring the mix into the session, on a muted track" in Export mix. Not for the range between markers. The file is copied into the session. |
| U34 | "Go to the mouse pointer", Ctrl+Space: arrangement (tested) and note editor (not tested), playing or stopped. |
| U35 | Shift+click on a layer: only that one is heard, and the loop goes round the selected range or the layer. A click on a layer heard alone plays from there; sweeping it still comps. |
| U36 | Ctrl+click on a Solo button, in the track list and the mixer, or the command "Clear the solos, or bring them back". What comes back is remembered until the program closes, not in the session. |
