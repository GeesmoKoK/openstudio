# Audit, round 3

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Tree of 2026-12-22 after the round 2 fixes. It was copied to a temporary directory and built there; the existing
`arrange_test` and `mixer_editors_test` passed. "Run" below means a probe of mine in that copy (synthetic events and
direct calls, offscreen, sandboxed HOME). "Test" means a test of the project. "Code" means reading only.

## Part A. Round 2 fixes

| Item | Verdict | Evidence |
|---|---|---|
| F4 preset library | **partly** | Built-ins met (test). VST3 with its own window: no preset UI (code). |
| F5 pre-roll in bars | met | Engine test checks where playback starts; take gate `process.cpp:617` (code). |
| F6 save as template | **partly** | Plain tracks met (test). Frozen tracks broken (run). |
| U4 fade curve handle | met | Tests (UI and engine). No handle on automatic crossfades. |
| U5 Add tracks, key T | met | Test (dialog); key by code. |
| U6 second tool, arrow on Alt | **partly** | Ctrl met (test, Split only). Alt with Range fails once a range exists (run). |
| Touch from inspector and Ctrl+Up/Down lets go | **partly** | Lets go (test), after about 0.62 s, not 0.5 s (code). New side effect, below. |
| Writing automation keeps a canvas drag and its points | **partly** | Drag kept (test). Undo and Escape destroy the points (run). |
| Export asks about the file written, stems too; dot kept | **partly** | Question met (test). Picking a format eats the dot (run). |
| VCA refuses effects on the inspector | **partly** | Drop refused (test). "+ Insert" and `addPlugin` still add (run). |
| MIDI link on switches, lists, VST3 parameters | met | `plugin_editor.cpp` `page()`, `mixer.cpp:939-946` (code, no test). |
| Vertical zoom, loop strip and audio editor | met | Loop strip (run); audio editor `audio_view.cpp` (code). No test. |
| Step input | **defects** | Two, below (run). |
| One stem file per track, equal names or "/" | met | Test (FLAC, MP3). |
| Insert time does not stretch a section ending there | met | Test (`section.duplicate`). |

### Defects, worst first

**D1. Undo and Escape erase written automation.** `Doc::amend` (`doc.cpp:43-52`) folds the written points into
whatever undo step is on top, or into the open gesture; a drag's step holds a snapshot taken before them
(`state.cpp:538`). Run:
- write pass running, move an event, keep writing, one Ctrl+Z: 9 points become 2;
- Escape during a drag while writing: 7 points become 1;
- pass that starts during a drag: one Ctrl+Z removes the move and all 3 points.

Acceptance: undoing or cancelling an edit made while automation is written keeps every written point; the pass is its own
undo step.

**D2. A timer splits the drag in progress.** The inspector's settle timer (`inspector.cpp:34`) calls `endMerge` on the
document 500 ms after a value change, whatever gesture is open by then. Run: change Volume, start dragging an event
within half a second, press Escape: the event stays at 4.25 qn instead of returning to 0, and the drag is two undo
steps. The mixer nudge timer (`mixer.cpp:1120`) and the MIDI idle timer (`midi_links.cpp:46`) do the same (code). A MIDI
controller moved during a mouse drag also cancels it, since it uses `edit`, not `amend` (code).
Acceptance: a settle timer closes only its own gesture; Escape restores the event.

**D3. A template made from a frozen track loses its instrument and inserts.** `session.cpp:48` empties `clips` and leaves
`extra.frozen`. Run: instrument track, freeze, save as template, create: an empty audio track, no inserts, still marked
frozen. Unfreeze then brings the old events back; for audio events their media is no longer in the pool.
Acceptance: the template holds the unfrozen track (kind, inserts) with no events.

**D4. Step input gets stuck.** `held` is cleared only by toggling Step, and note-offs are ignored while the editor is
hidden (`editors.cpp:55`, `71-80`). Run: hold a key, close the editor, release, reopen: every later note lands on the
same position (60, 62, 64 all at 0.00).
Acceptance: hiding the editor or opening another part clears the held keys.

**D5. Undo does not move the step cursor back** (`editors.cpp:83`). Run: enter a note, Ctrl+Z, play: it lands one step
later, leaving a gap.

**D6. Smaller.**
- `dialogs.cpp:548`: typing `mix v1.2` and then picking FLAC gives `mix v1.flac` (run).
- `inspector.cpp:230`: "+ Insert" is shown on a VCA (run).
- `canvas.cpp:468`: with the Range tool and a range present, Alt-click on an event outside it selects nothing (run).
- `session.cpp:39`: a template named `.live` is saved and never listed (run).
- `plugin_editor.cpp:412-418`: saving under an existing preset name replaces it without asking, in every session, with
  no undo (code).
- `plugin_editor.cpp:385-389`, `412`: a library file that does not parse reads as empty, and the next save overwrites it
  (code).

## Part B. New differences

### F7. The metronome has no level, sound or "only when recording" setting
**Reference.** A setup window sets sample and level for beats, accents and subdivisions, "Click in Playback" can be
turned off, and each output has its own click button and level. MANUAL/Recording_Topics/Metronome_Control.htm
**OpenStudio.** Only on/off and a one-bar count-in (`commands.cpp:113-131`). The engine reads `clickGain`,
`clickAccentGain` and `clickDuringRecordOnly` (`build.cpp:627-629`); nothing in `src/` writes them.
**Impact.** A click too loud or too quiet against the song cannot be adjusted, and it cannot be left on for takes only.
**Acceptance.** Click and accent level and a "click while playing" switch, reachable from the metronome button, saved in
the session, heard at once.

### F8. No Save New Version or Restore Version
**Reference.** File > Save New Version keeps an alternative or incremental copy beside the session; Restore Version
lists them. MANUAL/Saving%2C%20Import%20and%20Export/Saving%20Options.htm
**OpenStudio.** File has Save, Save as, `.song` and template (`main_window.cpp:536`). No command for versions; autosave
is a recovery copy only.
**Impact.** Trying another arrangement or mix means inventing file names by hand.
**Acceptance.** "Save new version" with a name writes a copy and keeps working on the chosen one; "Restore version"
lists them with dates and opens one; media is not duplicated.

### F9. No shared copies of instrument parts
**Reference.** Duplicate Shared (Shift+D) makes parts that share content, marked with an icon; Separate Shared Copies
splits one off. MANUAL/Editing_Topics/Common_Editing_Actions.htm
**OpenStudio.** Only independent duplication (`commands.cpp:241`). The model already supports sharing (`midiPool` and
`midiId`, `midi_ops.cpp:36`; `.song` import makes them, `song_reader.cpp:254`), so duplicating such a part links the two
silently, with no mark and no way to separate them (code).
**Impact.** A change to a repeated drum or bass part has to be made in every copy.
**Acceptance.** Both commands exist, shared parts are marked, editing one changes all, separating stops it.

### U7. The Arrow tool cannot select a range
**Reference.** In the upper half of a track the Arrow becomes a range crosshair; double-click splits at the point or at
the range borders. MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm
**OpenStudio.** The whole body of an event moves it, at any height (`canvas.cpp:559-575`); double-click opens the editor
(`canvas.cpp:979`). Range needs tool 2 or holding Ctrl with Range as second tool.
**Impact.** Cutting out a breath or a bad word is the commonest audio edit and takes tool switches.
**Acceptance.** A switch that, on tracks of normal height, gives range selection in the upper half and move in the lower
half, with the cursor showing which.

### U8. Right-click on the arrangement offers no tools
**Reference.** Right-click in open space lists the mouse tools and editing commands.
MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm
**OpenStudio.** The empty-space menu has paste, add track, markers and time commands, no tools (`canvas.cpp:999`).
**Impact.** Changing tool means travelling to the toolbar or using number keys.
**Acceptance.** Both canvas menus start with the tool list, the current one checked.

### U9. Step input has no toolbar
**Reference.** The Step button shows Enable, Follow Q, Step Length, Back (erases the last note and returns) and Rest.
MANUAL/Recording_Topics/Step_Recording.htm
**OpenStudio.** One "Step" button (`editors.cpp:42`). Rest and back are commands with no key, button or menu
(`editors.cpp:156-157`), found only in the key-command dialog; back moves the cursor and erases nothing.
**Impact.** Rests and corrections cannot be entered without assigning keys first.
**Acceptance.** While Step is on, Rest, Back and step length are visible; Back removes the last step's notes.

Seen and not written up: no computer-keyboard MIDI input (MANUAL/Setup_Topics/Set_Up_Your_MIDI_Devices.htm); no tuner
processor (MANUAL/Built-In_Effects_Topics/Metering,_Analysis,_and_Signal_Generation.htm); automatic crossfades cannot be
dragged to move or bend them, and Shift does not edit fade length and curve together (Arrange_View_Mouse_Tools.htm).

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Untested: "Gain envelope editor" | It is tested: `mixer_editors_test.cpp:420-422` draws it and checks the gain. |
| Tested: Editors "score" | The test only opens it (`mixer_editors_test.cpp:401-403`). No score edit is tested. |
| Tested: Editors "drum" | The test only checks the view appears (`:406`). "pattern" is only created (`:408-409`). |
| Untested | Lacks vertical zoom from the loop strip (the test drags lower down). |
| Missing | Lacks metronome settings, versions, shared copies, arrow range, computer-keyboard MIDI, tuner, crossfade editing. |

## Not checked
Real sound card, MIDI controller and VST3 window behaviour; touch release timing was not measured; templates with
sampler or impulse files stored by relative path; anything in a visible window.
