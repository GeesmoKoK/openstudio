# Audit, round 17

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round17`, build `build-audit`; 63 of 63 ctest entries passed. "Run" means a probe of mine
(`tests/probe.cpp`, offscreen; it calls `ops::` functions and commands, not mouse gestures, unless said);
"Test" means the copy's own tests cover it; "Code" means reading only. Line numbers are those of the copy.
Tempo is 120 in 4/4 unless said; positions are in quarter notes (qn).

## Part A. Round 16 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 loops through folders and scenes | Partly | Test for drag and scene sends. Run: "Put tracks in a folder" still makes a loop (D5). Code only: sidechains left out on recall (`mixer_ops.cpp:395`) |
| D2 print of live input | Not re-run | Test |
| D3 note commands with the editor closed | Met | Test. Code: macros, menus and MIDI links go through the same wrapped command (`editors.cpp:289`); not run from each, nor detached |
| D4 clip counter | Partly | Test for rebuild and hidden mixer. Run: kept when another session is opened (D9) |
| F46 sections take their content | Partly | Run: locked events (D1), Main automation (D2), signatures (D3), tempo glides (D4). Met in the probes for events over the edges (looped and audio), layers, a group, undo, sections stored in seconds |
| F47 extract chords | Partly | Run: D8. Code only: loop, trim, transpose come through `heardNotes`; 3/4 and 6/8 not run |
| F48 bar line drag | Partly | Run: D6, D7 |
| U46 instrument in the track column | Met | Test. Code: VST3 instruments are found by the slot's "instrument" mark (`mixer_ops.cpp:205`); MIDI and frozen tracks get no control; widths not tried on screen |
| U47, U48 scene names, section colours | Met | Test |

### Defects, worst first

**D1. Moving a section duplicates a locked event inside it, and drags the original to the old section start.**
Run: A 0..8, B 8..16; a locked part at 2..4 in A. Move A to 8. Result: two parts named "lock", the locked one at
0..2 (now inside B) and an unlocked copy at 10..12. The removal keeps locked events (`ops.cpp:352`) and then pulls them
back to the old section start, while the content taken along includes them too (`ops.cpp:1229`); `paste` adds them
unlocked (`ops.cpp:816`).
Acceptance: after the move there is exactly one of it, either still where it was (at its time) or moved with the section
and still locked; choose one and say so.

**D2. Automation on Main inside a moved section is deleted; a copied section does not get it.**
Run: A 0..8 with Main volume points at 1 (0.2) and 3 (0.5), a point at 10 (0.9). Move A after B: only one point is left
(2 = 0.9). Copy A to 16: the three points stay as they were, none in the copy. The content is collected from
`p["tracks"]` only (`ops.cpp:1228`), while `removeTime` clears Main's lanes too (`ops.cpp:1143`). Round 16 asked for
"also on Main".
Acceptance: Main's points travel with a move and are repeated by a copy and by "Duplicate section".

**D3. Moving a section with another time signature scrambles the bar lines of the whole song.**
Run: A 2 bars of 4/4, B 3 bars of 3/4, C 2 bars of 4/4, 6/8 from qn 25. Drag B to the front. Expected 3/4 at 0, 4/4 at
qn 9, 6/8 at 25. Got 3/4 at bar 0 (only 2 bars long), 4/4 at qn 6, again at qn 10, and 6/8 at qn 14; a note that was on
the 6/8 bar line at qn 25 no longer is. `insertTime` only shifts signature changes when the length is a whole number of
bars of the meter at the destination (`ops.cpp:1122`), not of the section's own.
Acceptance: after the move every bar keeps its meter and the later changes stay on the same music.

**D4. A section whose tempo glides to its end loses the glide.**
Run: tempo 120 gliding to 60 over A (0..8), 60 over B, 200 from 16. Move A to 16: A now glides 120 to 200. The copied
points keep "LINEAR" but not the value they glide to (`ops.cpp:1243`, `:1257`).
Acceptance: inside the moved or copied section the tempo at every beat is what it was.

**D5. "Put tracks in a folder" can still close a routing loop.**
Run: folder Box holds Wave; Print (below Box) takes its input from Box. Select Wave and Print, run "Put tracks in a
folder" (`commands.cpp:569`). The new folder is inside Box, so Print now hears itself; the message is "routing feedback
loop detected" (the engine refuses the load, as in round 16's D1).
Acceptance: the command refuses, or drops the input, with a message; `mix::inLoop` is false afterwards.

**D6. The bar line drag misses with a glide before it, and moves the audio of frozen tracks.**
Run, glide: 120 gliding to 100 at qn 8; `fitBar` of qn 16 to 1 s later reports success and puts the bar at 10.589 s
instead of 10.176 s (changing the point at 8 also changes how long the glide into it lasts; `ops.cpp:1208`).
Run, frozen: audio event at 4 s on a frozen track; fit the bar at qn 8 to 5 s: the track unfreezes and the event is at
5 s. The times to keep are collected from the rendering (`ops.cpp:1210`) before `editTempo` unfreezes (`:1211`).
Acceptance: the bar lands within 1 ms of the drop with a glide before it; the frozen track's events keep their seconds.

**D7. The bar line drag keeps audio in place but moves the track's automation.**
Run: event at 4 s with volume points at 4 and 5 s, "Automation follows events" on (the default); fit qn 8 to 5 s: the
event stays at 4 s, the points are at 5 and 6 s. Only clips are put back (`ops.cpp:1210-1214`).
Acceptance: on tracks whose audio stays in time, the points over it stay in time too.

**D8. "Extract to chord track": off-beat places, muted events, typed chords in a gap.**
Run: (a) a part starting at qn 0.5 with C played at qn 2 writes the chord at 1.5: beats are counted from the start of
the selection, not from the bar (`globals.cpp:448`). (b) A muted event (Shift+M) is read like any other
(`globals.cpp:434`). (c) Two selected parts at 0..4 and 12..16 and a typed G at 8: the G is deleted (`globals.cpp:457`
replaces everything from the first to the last part).
Acceptance: chords fall on the song's beats; muted events are not read; chords where no selected part lies are kept.

**D9. The clip counter carries over to the next session.**
Run: one over, then the document is replaced as on open (`Doc::reset`): Main still says "1 clip"
(`mixer.cpp:269` is never set to 0 on a new document).
Acceptance: it starts at 0 in every session opened or created.

## Part B. New differences

### Functional

#### F49. Missing files cannot be located in one go
**Reference.** MANUAL/The_Browser_Topics/Pool_Tab.htm: besides "Locate File" for one clip there is "Locate Missing
Files", for a session whose files have been moved.
**OpenStudio.** Run: a session with two missing files opens with no dialog; no command matches "missing". Code: only the
pool's "Locate file..." on one source (`browser.cpp:251`), which relinks that one id.
**Impact.** A renamed or moved audio folder means one file dialog per take.
**Acceptance.** Opening with missing files says how many and offers to locate them; choosing a folder (or one file)
relinks every missing file found there by name, searched in subfolders, as one undo step.

#### F50. A plug-in has no default preset
**Reference.** MANUAL/Mixing_Topics/Effects_Signal_Routing.htm: the preset menu of a plug-in window can set a default
preset (besides store, replace, load, import and export).
**OpenStudio.** Code: every new insert gets the factory values (`addInsert`, `mixer_ops.cpp:123`); the preset bar has
save and delete only. Searched `default preset`, `defaultPreset`, `preset.default`; run: no such button or command.
**Impact.** The usual EQ or compressor starting point is loaded by hand on every channel.
**Acceptance.** "Set as default" and "Clear default" for a plug-in, kept between sessions; a newly added instance starts
with it. Existing inserts and opened sessions do not change.

#### F51. The click cannot be limited to the count-in
**Reference.** MANUAL/Recording_Topics/Metronome_Control.htm: the metronome setup has "Click Only in Precount", off by
default, next to the precount bars.
**OpenStudio.** Run: the only check box is "Click while playing, not only while recording". Code: of when the click sounds the engine
reads only `clickDuringRecordOnly` and `countInBars` (`engine/core/build.cpp:640-641`); searched `precount`, `countInOnly`.
**Impact.** Musicians who want a count and then no click (and no bleed into the microphone) must toggle it by hand.
**Acceptance.** A check box in the metronome settings: with it on, the click sounds during the count-in and stops where
recording starts.

### UI

#### U49. A plug-in window has no tabs for the channel's other inserts
**Reference.** MANUAL/Mixing_Topics/Effects_Signal_Routing.htm: with several effects on a channel they appear as tabs at
the top of the plug-in window for switching between them.
**OpenStudio.** Run: the window of a built-in effect on a channel with two inserts has power, preset save and delete,
A/B, copy across and reset; nothing to reach the other. Code: one dialog per insert (`main_window.cpp:323-341`); the
tabs in `plugin_editor.cpp` are parameter pages.
**Impact.** Working down a chain means going back to the console for every plug-in.
**Acceptance.** A row with the channel's inserts in the built-in plug-in window; a click shows that one in the window.

#### U50. Settings cannot be pasted from one instance into another in the window
**Reference.** MANUAL/Mixing_Topics/Effects_Signal_Routing.htm: the plug-in window has Copy and Paste, which carry the
settings of one instance to another of the same plug-in.
**OpenStudio.** Run: no such button or command ("Copy across" is between A and B of one instance). "Copy insert" /
"Paste insert" (`mixer.cpp:982`, `:1296`) add another insert instead of setting an existing one.
**Impact.** Matching the compressors of two microphones means remove and paste, or saving a preset.
**Acceptance.** Copy and Paste in the plug-in window; Paste is offered only for the same plug-in, changes parameters
only and is one undo step.

#### U51. A plug-in cannot be hidden from the lists
**Reference.** MANUAL/The_Browser_Topics/Instruments_and_Effects_Tabs.htm: a plug-in's right-click menu has Hide (next to
Favorite), and the browser can be reset to show all again.
**OpenStudio.** Code: that menu has only "Favourite" (`browser.cpp:100-112`); searched `hide` there.
**Impact.** A scanned VST3 folder fills the browser and every insert menu with things never used.
**Acceptance.** "Hide" in the browser menu removes it from the browser and the insert and instrument menus; "Show hidden"
brings them back. Sessions that use it are not affected.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Global: "arranger sections (... dragged with all that is in them)" | Not true for locked events, Main automation, other meters and glides (D1 to D4) |
| Global: "a bar line dragged to fit the tempo" | Glides, frozen tracks, automation (D6, D7) |
| Global: "chords taken from instrument parts" | D8 |
| Mixer: "a clip counter on Main" | Not reset between sessions (D9) |
| Recording: "also with other channels as input" | A loop can still be made by packing into a folder (D5) |
| Missing | Add locating all missing files, default presets, click only in count-in, insert tabs, pasting plug-in settings, hiding plug-ins until built |

## Not checked
- Real audio devices, VST3 plug-ins, a physical controller, a visible window.
- Save and reopen after moving a section; shared copies and frozen tracks in a moved section; Ctrl+Alt drag.
- Scene recall with sidechains; note commands from macros, MIDI links and a detached editor; narrow track column.
- Drum, pattern, score and audio editors and video: no difference from them is reported here.
- Manual pages were read on 2026-12-27 through a fetch tool that returns a condensed text, not the raw page.

## Outcome (2026-12-27)

The nine defects and the six differences were checked in the code; the manual pages were not opened a second time. All are
done and tested (`testRound17` in `tests/arrange_test.cpp`, run as `arrange_test round17`), without a sound card. The tests
of the nine defects were also seen to fail with the earlier code.

| Item | What was done |
|---|---|
| D1 | A locked event goes along with its section and is still locked where it lands; there is one of it. |
| D2 | The automation of Main goes along, moved or copied. |
| D3 | Tempo and signatures are put together again from the stretches of the song, so every bar keeps its meter. A section that does not begin and end on bar lines leaves the signatures alone (not tested). |
| D4 | A glide that is cut off by the edge of a section reaches the tempo it had there, 0.001 beats before the edge. |
| D5 | "Pack folder" is refused, with a message, when one of the tracks would hear itself. |
| D6 | The bar line lands where it was let go, also after a glide; a frozen track is unfrozen first and its events stay in time. |
| D7 | Automation stays in time with the audio, on the tracks whose audio does. |
| D8 | Chords are read on the beats of the bar, without muted events, and chords between the parts are left as they were. |
| D9 | The clip count starts at 0 with another session. |
| F49 | "Locate missing files..." (Tools, and the menu of the pool) looks in a folder and its subfolders by name; of several with the name it takes the one whose folders are the most alike. It is offered when a session with missing files is opened (the question itself is not tested). |
| F50 | "Set as default" and "Clear default", in the window of the plug-in and in the menu of the insert. For all new inserts and instruments; those there are do not change. VST3 not tested. |
| F51 | "Click only during the count-in" in the metronome settings. |
| U49 | The inserts of the channel in a row at the top; a click shows that one in the same window. Only for built-in plug-ins: a VST3 plug-in has its own window. |
| U50 | "Copy settings" and "Paste settings", in the same two menus. The menu of the insert is not tested. |
| U51 | "Hide" and "Show hidden" in the menu of the browser; hidden plug-ins are not in the menus either. Songs that use them do not change. |
