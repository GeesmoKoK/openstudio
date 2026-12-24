# Audit, round 8

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen snapshot of 2026-12-24 after the round 7 fixes, built in a scratch directory; the 46 ctest entries of the project
passed (`arrange_test round7` among them). "Run" means a probe of mine in that copy (direct calls, commands, synthetic
events, offscreen renders, sandboxed HOME). "Test" means a test of the project. "Code" means reading only. Line numbers
are those of the snapshot, under `src/` unless said otherwise.

## Part A. Round 7 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 frozen tracks and tempo or time edits | met | Test. Run: a tempo change unfreezes and the event is back. What the unfreeze throws away: new D1. |
| D2 no input box on a frozen track | met | Test. |
| D3 paste into a looped part | met | Test. Run: two notes pasted at beat 7 of a 4-beat loop land at content beats 3 and 1. |
| D4 stems with something soloed | met | Test. |
| F19 stems as when soloed | **partly** | Test for sends, buses and master. A sidechain key is lost, new D3 (run). |
| F20 Alt-drop replaces audio | met | Test. Run: a reversed 3 s event given a 1 s file keeps its length (silence after the file). |
| F21 duplicate with and without events | met | Test. |
| U19 drag an insert | met | Test (console to arrangement track). The inspector as target has no test. |
| U20 pool menu | met | Test. Code: rename keeps the folder part of a relative path. "Show in folder" not run. |
| U21 freeze options | met | Test. Run: two tracks frozen at once both finish (two undo steps). A 10 ms limiter comes out of the freeze on time (onset 0.15 ms). |

### Defects, worst first

**D1. Unfreezing deletes whatever was put on the frozen track, without a word.** Run: freeze an audio track, add an
insert (a delay) and an event at 6 s, then change the tempo: the track unfreezes by itself and has only the old event and
the old insert. "Unfreeze" by hand does the same. `ops::unfreeze` (`ui/arrange/ops.cpp:734-741`) replaces `kind`, `clips`,
`fx` and `lanes` with the saved ones. Nothing stops adding to a frozen track (`ArrangeState::addPlugin` and `importAudio`,
`ui/arrange/state.cpp`, code). The automatic message only says the track was unfrozen; undo is the only way back.
Acceptance: after unfreeze (manual or automatic) events and inserts added while frozen are still there, or adding them to
a frozen track is refused.

**D2. Freeze loses the sidechain, so a ducked or keyed track is rendered unprocessed.** Run: steady tone with
`sonora.ducker` keyed from a kick track (depth 40 dB). Level during a kick hit: 0.003 in a dry stem, **0.283 in the frozen
file** (no ducking at all). `ArrangeState::isolate` (`ui/arrange/state.cpp:422`) keeps one track only, so the key source is
gone. Code: "Bounce to new audio track" uses the same function, and then mutes the original.
Acceptance: the frozen (and bounced) file of a keyed track has the same level during a hit as the track had before.

**D3. Stems "as when soloed" lose the sidechain too.** Same session, export the keyed track: dry stem 0.003 during the
hit, "as when soloed" (the default) 0.283. The solo sets are built from outputs and sends only
(`engine/core/build.cpp:336-355`), so the key source is muted (`engine/core/process.cpp:796-801`). Code: the solo button
in the console follows the same rule.
Acceptance: soloing or exporting a keyed track keeps the key feeding it, without the key track being heard.

## Part B. New differences

### Functional

#### F22. Notes cannot be nudged: Alt+arrows in the note editor move the whole part
**Reference.** Alt+Left and Alt+Right move the selected events or notes by the snap value, with Ctrl by a bar.
MANUAL/Editing_Topics/Common_Editing_Actions.htm
**OpenStudio.** The editor routes only `editor.`, `note.` and `audio.` keys (`ui/editors/editors.cpp:28`) and has no nudge
command, so the window's `event.nudgeRight` (`ui/arrange/commands.cpp:359`) runs. Run: note view ignores the Alt+Right
shortcut override; `event.nudgeRight` with the part open moves the part from beat 4 to 4.25 and the note stays at 1.
**Impact.** The habitual key for tightening a note shifts the whole part, easily unnoticed.
**Acceptance.** With the editor focused the four keys move the selected notes; the part does not move.

#### F23. No "Duplicate and insert"
**Reference.** Alt+D duplicates and pushes the following material later to make room.
MANUAL/Editing_Topics/Common_Editing_Actions.htm
**OpenStudio.** Only Duplicate, Duplicate shared and Repeat (`ui/arrange/commands.cpp:276-287`); no command or key uses
Alt+D (code). With ripple edit off the copy lands on top of what follows.
**Impact.** Adding a bar or a fill in the middle takes selecting and moving everything after it first.
**Acceptance.** Alt+D on an event followed by another puts the copy after the first and moves the second by the same
amount.

#### F24. Channel settings cannot be copied and pasted
**Reference.** Ctrl+C on a selected channel and Ctrl+V on others carries level, pan, inserts and sends.
MANUAL/Mixing_Topics/The_Console.htm
**OpenStudio.** Ctrl+C and Ctrl+V act on one insert; "Copy whole chain to the other selected channels" carries inserts only
(`ui/mixer/mixer.cpp`, `mixer.insert.copy`, `mixer.chain.copy`; code).
**Impact.** Making a double sound like the lead means setting level, pan and every send by hand.
**Acceptance.** Copy on a channel and paste on two others gives them its level, pan, inserts and sends, in one undo step.

### UI

#### U22. Input and output are set for one channel even with several selected
**Reference.** With several channels selected, choosing an input or output on one sets all of them.
MANUAL/Mixing_Topics/The_Console.htm
**OpenStudio.** `Console::inputMenu` and `outputMenu` (`ui/mixer/mixer.cpp:1033-1058`) edit only the clicked `id`, although
level, pan mode and mute act on the selection (code).
**Impact.** Routing eight drum tracks to a bus afterwards is eight menu visits (or making a new bus).
**Acceptance.** Three channels selected, output chosen on one: all three have it.

#### U23. An effect dropped on the Sends area becomes an insert
**Reference.** Dragging an effect onto a channel's send slot creates an effects channel with it and a send to it.
MANUAL/Mixing_Topics/The_Console.htm
**OpenStudio.** `Strip::dropEvent` (`ui/mixer/mixer.cpp:864-875`) appends an insert wherever on the strip the drop lands,
the send rack included (code).
**Impact.** The usual way to add a reverb return puts the reverb on the track itself, fully wet or in series.
**Acceptance.** Dropping an effect on the send rack makes an FX channel named after it, holding it, and a send from the
channel.

#### U24. A bus or effects channel does not show what feeds it
**Reference.** Their input display counts the tracks routed or sent to them; clicking it lists them, and picking one
selects that channel. MANUAL/Mixing_Topics/The_Console.htm
**OpenStudio.** The input button is hidden on anything but a source channel (`ui/mixer/mixer.cpp:366-368`), and no other
list of feeders was found in the mixer or inspector (code).
**Impact.** To know what goes into a bus, every channel's output and sends must be read.
**Acceptance.** A bus with two routed tracks and one send shows 3, lists their names, and a pick selects the channel.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Tested: "freeze with a choice of tail..." | No test with a sidechain (D2) or with things added while frozen (D1). |
| Tested: "as when soloed (sends, buses, master)" | Not for sidechain keys (D3). |
| Tested: "drag an insert to another strip, a track or the inspector" | The inspector target has no test: the only `"type", "insert"` drop in the tests goes to the arrangement. |
| Missing | Lacks: nudging notes (F22); duplicate and insert (F23); copy and paste of channel settings (F24); input or output for several channels; effect drop on sends; list of what feeds a bus; post-roll (MANUAL/Recording_Topics/Activating_Recording.htm); locking a track (MANUAL/Editing_Topics/Lock_Track_Lock_Event.htm); session information and track or channel notes (MANUAL/Fundamentals_Topics/Session%20Information%20and%20Track%20Notes.htm; the `.song` reader already warns that notes are not shown); sync points and snap to zero crossings (MANUAL/Editing_Topics/Events.htm); splitting the notes that cross a split point (MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm). Searched `src/ui` for command ids and words (post roll, lock track, notes, sync point, zero cross). |

## Not checked
A sound card or a visible window; VST3 (including duplicate and freeze with them); MIDI links on duplicated tracks; stems
of folders, cue mixes, muted tracks, duplicate names, lossy formats and marker ranges beyond the existing tests; a frozen
track through tempo glides, signature changes, session import and templates beyond the existing tests; auto tail with a
very long reverb; live playback of solo with a sidechain (only offline renders); replacing audio under looped, layered or
grouped events; the pool menu with saved versions and two items on one file.

## Outcome (2026-12-24)

Every claim was checked in the code, in a render or in the manual, and is true. All of it is fixed and tested
(`testRound8` in `tests/arrange_test.cpp`, run as `arrange_test round8`).

| Item | What was done |
|---|---|
| D1 | Unfreezing removes only the rendering. Events, layers and inserts added meanwhile stay; the inserts come after the old ones. Audio added to a frozen instrument track comes back as an audio track below it. Same for the automatic unfreeze, import and templates. |
| D2 | Freeze and both kinds of bounce through the channel render the key sources (and all that feeds them) along with the track, without hearing them. |
| D3 | Solo keeps the keys of whatever is heard running, but their outputs and sends reach only the key. This is the engine's solo, so it holds for playback and for stems. |
| F22 | Alt and Ctrl+Alt with the arrows move the selected notes while the note editor has the focus; without a selection nothing moves. Notes stop at the start of the content and at the end of a loop. |
| F23 | "Duplicate and insert", Alt+D, in the Edit and event menus. |
| F24 | Ctrl+C and Ctrl+V on channels, also in the channel menu: level, pan, inserts, sends. The instrument, the cue sends and the routing of the target stay. A send or key that would feed back is left out. |
| U22 | Input and output are set for all selected channels (input: those of the same kind). |
| U23 | An effect dropped on the send rack makes an effects channel with it and a send. |
| U24 | Buses, effects channels and cue mixes show how many channels feed them; the list selects one or all. |
| Part C | PARITY corrected; the inspector as target of a dragged insert now has a test. |

Not run: solo switched on and off during playback with a key (the change is ramped over one block, by reading).
