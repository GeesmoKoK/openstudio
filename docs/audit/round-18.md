# Audit, round 18

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round18`, build `build-audit`; 64 of 64 ctest entries passed.
"Run" means a probe of mine (offscreen; it calls `ops::` functions, commands or widgets, not a visible window);
"Test" means the copy's own tests cover it; "Code" means reading only. Line numbers are those of the copy.
Tempo is 120 in 4/4 unless said; positions are in quarter notes (qn).

## Part A. Round 17 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 locked events move with sections | Met | Test. Run: a locked part over an edge is cut there like any other and both halves stay locked |
| D2 Main automation | Met | Test |
| D3 meters follow sections | Met, within the stated limit | Run: A 4/4, B 3/4, C 6/8, D 4/4 with four tempi; moved left, right and past the end and back, tempo and meters are those of before; copy too. A section off the bar line leaves signatures alone, as stated |
| D4 glides cut by a section | Met | Run: glides over both edges, to the front and to the end, tempo at every half beat within 1e-13 bpm; back again the same. The map keeps 4 extra points after 1 or 10 round trips (no piling up) |
| Sections with audio | Met | Run: follow, stretch and fixed tracks, one event over both edges: each piece keeps its offset and length. Saving and reopening not run |
| D5 "Pack folder" | Met | Test. Code: the new edges all pass through the folder that is checked |
| D6 bar line with glides, frozen | Met | Run: glides before and after, the same bar fitted twice: error under 1e-8 s, no more points the second time. Frozen: test |
| D7 automation stays with audio | Met, within the stated limit | Test. Code: Main, buses and MIDI tracks keep their beats |
| D8 extract chords | Met | Test (off-beat part, muted part, typed chord in a gap). Run: 6/8. Code only: overlapping parts, 3/4 |
| D9 clip counter | Met | Test |
| F49 locate missing files | Partly | Run: relinks, plays, undoes; a relative path and a link loop do no harm. Linked folders and unreadable files: D3, D4 |
| F50 default preset | Partly | Run: a new instrument track gets it; MIDI import and a built-in template do not (D1). Code: replacing an insert and the new tracks dialog apply it; opening a session and importing tracks do not call it |
| F51 click in the count-in only | Met | Test. Code, pre-roll, loop and punch: with the switch on, the click depends only on the count-in state (`engine/core/process.cpp:579`) |
| U49 inserts in the plug-in window | Partly | Run: switching, two windows, removing and undo work. Width and focus: D2, D5 |
| U50 copy and paste settings | Met | Test. Code: an external sidechain switch pasted without a source falls back to the own signal |
| U51 hidden plug-ins | Met | Test. Code: favourites and recent are built from the filtered trees (`browser.cpp:386-425`) |

### Defects, worst first

**D1. The default preset is ignored by MIDI import and by the built-in templates.**
Run: set a default for the piano, open a `.mid` file: the new track's piano has the factory value (first parameter 0
instead of 0.23). Set a default for the compressor, create the "podcast" template: Host has threshold -18 (factory)
instead of -37.8. Both write the slot by hand: `main_window.cpp:418`, `session.cpp:114` (code: the other built-in
templates go through the same line). The claim is "for all new inserts and instruments".
Acceptance: every instance created by these two paths starts with the default; user templates and opened sessions
keep what they stored.

**D2. The row of inserts makes the plug-in window wider than the screen.**
Run: a track with 12 different built-in effects, open one: the window's minimum width is 1452 px (16 compressors:
1422 px; with 2 or 8 compressors it stays at 761). It cannot be narrowed to fit a 1366 px screen, and the sidechain
and Mix controls sit at the far right. `plugin_editor.cpp:478-493` puts every name in one `QHBoxLayout`.
Acceptance: with 20 inserts and long names the window's minimum width does not grow (elide, scroll or wrap).

**D3. "Locate missing files" does not look into linked folders.**
Run: a folder whose `Audio` is a symbolic link to the folder with the missing file: 0 found. The walk at
`state.cpp:740` has no `FollowSymlinks`.
Acceptance: the file is found through the link; a link that points back up still ends.

**D4. It relinks to a file that cannot be read, and counts it as found.**
Run: `Media/tone.wav` without read permission (the better match by folders) and a readable `copy/tone.wav`: the
unreadable one is taken, `missingMedia()` is then empty and playback is silent. `state.cpp:731` and `:740-746` look at
names and existence only.
Acceptance: an unreadable candidate is passed over, or stays reported as missing.

**D5. Changing insert with the keyboard loses the focus.**
Run: focus on the second name in the row, Space: the window shows that insert and no widget has the focus
(`main_window.cpp:347` deletes the widget that had it).
Acceptance: after the switch the focus is on that insert's name in the new row.

## Part B. New differences

### Functional

#### F52. The sampler and the drum pads cannot be given a sound
**Reference.** MANUAL/Built-In_Instruments_Topics/Presence.htm: third-party sample files (EXS, Giga, Kontakt up to 4,
SoundFont) are loaded by dragging a file onto the instrument window or its track, or through the Files tab; a missing
sample is asked for.
**OpenStudio.** Run: a track with "Sampler (WAV/SFZ/SF2)" and a note renders peak 0; its window offers power, presets,
A/B, copy across, reset and parameters, nothing to load. Code: the engine has `loadFile` and `loadPadSample`
(`engine/dsp/src/sampler.cpp:66`, `:145`), and nothing in `src/` or `engine/core` calls them (searched `loadFile`,
`loadPadSample`, `SampleLoadable`, `PadLoadable`; no drop handler in `plugin_editor.cpp`). The pads only play their
built-in synthetic sounds. Not listed in PARITY.md.
**Impact.** The sampler is a silent instrument, and no own kit can be built.
**Acceptance.** "Load sample..." and file drop on the Sampler (WAV, SFZ, SF2) and on each drum pad; it sounds, is
saved with the session, survives undo and reopening, and takes part in "Locate missing files".

#### F53. Drum hits cannot be painted by dragging
**Reference.** MANUAL/Editing_Topics/Note%20Editor.htm: in Drum view, click-dragging with the Paint tool enters
several notes at the divisions of the Quantize value; with Alt it draws a line of notes.
**OpenStudio.** Run: pencil, grid 1/16, drag over 8 steps of an empty lane: one note, carried along to where the drag
ended. A Line tool drag also adds one note. Code: `insert` sets `drag_ = drums_ ? Move : Right` (`note_view.cpp:357`).
(The Pattern view does paint; the Drums view does not.)
**Impact.** A bar of hi-hats is sixteen clicks.
**Acceptance.** A drag along a drum lane puts one note on each grid step passed, without duplicates, as one undo step.

#### F54. A drum map cannot be kept for other songs
**Reference.** Same page: a drum map is saved with "Store Preset" in the Pitch Names menu, chosen again later, and a
map file can be imported by dropping it on the pitch names.
**OpenStudio.** Code: the row menu offers only "New from" the two built-in maps and the maps of this session
(`note_view.cpp`, `rowMenu`); `drumMaps` is read and written nowhere else in `src/`. So `ops::importTracks`
(`ops.cpp:1472`) brings a track's `drumMapId` without the map, and its names and row order are lost (code, not run).
A session saved as a template does keep it (code).
**Impact.** Kit names and row order are typed again for every song.
**Acceptance.** "Save map..." and "Load map..." (a file or a library kept between sessions); importing a track brings
its map.

### UI

#### U52. The track inspector has no group selector
**Reference.** MANUAL/Editing_Topics/Track_and_Event_Inspectors.htm: the track inspector has a "Group" field that
assigns the track to a track group.
**OpenStudio.** Run: the combo boxes in the inspector of a grouped track are Input, Tempo, Quantize, Record, Output
and Automation; no group (searched `group` in `inspector.cpp`: only event groups and groups of output targets).
Membership in an existing group can be changed from the console's menu (`mixer.cpp:1145`); the track commands only
make a new group or ungroup.
**Impact.** While working in the arrangement one cannot see or change there which group a track is in.
**Acceptance.** A "Group" choice in the track inspector with "None" and the session's groups, one undo step.

#### U53. Key commands cannot be exported, imported or listed as text
**Reference.** MANUAL/Fundamentals_Topics/Key_Commands.htm: a mapping can be imported, exported and exported as a
text sheet (there are also schemes imitating other programs, not asked for here).
**OpenStudio.** Run: the dialog's buttons are Assign, Clear, Default and Reset all. Code: the keys live in
`QSettings` under "keys" (`dialogs.cpp`, key commands dialog).
**Impact.** A user's keys cannot be taken to a second machine or printed.
**Acceptance.** Export and Import of a mapping file, and "Export as text".

#### U54. Recent sessions cannot be pinned
**Reference.** MANUAL/Pages_Topics/Start.htm: entries of the Recent Files list can be pinned so that they stay.
**OpenStudio.** Code: the start page shows the first 10 of the recent files as plain buttons (`dialogs.cpp:117-125`);
`Session::remember` keeps 20 by age (`session.cpp:290-295`); there is no pin.
**Impact.** A long-running project drops off the list after ten other files.
**Acceptance.** A pin on each entry; pinned sessions stay at the top however many others are opened, across restarts.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Mixer: "settings copied ... or kept as its default" | The default is not applied by MIDI import and built-in templates (D1) |
| Mixer: "the other inserts of the channel at the top of the window" | Width with many inserts (D2) |
| Panels: "look for all missing files in a folder" | Linked folders and unreadable files (D3, D4) |
| Missing | Add loading samples into the sampler and pads, drag painting and stored maps in the drum editor, group in the inspector, key command files, pinned recent files until built |

## Not checked
- Real audio devices, VST3 plug-ins, a physical controller, a visible window.
- Save and reopen after a section move; scene recall; default and copied settings with VST3 or macro links; a damaged
  default preset file.
- Count-in with pre-roll, loop and punch by running; hidden plug-ins with search by running.
- Score, audio and video editors, macro controls, tempo detection, zooming: no difference from them is reported.
- Manual pages were read on 2026-12-27 through a fetch tool that returns a condensed text, not the raw page.

## Outcome (2026-12-27)

The five defects and the six differences were checked in the code; the manual pages were not opened a second time. All are
done and tested (`testRound18` in `tests/arrange_test.cpp`, run as `arrange_test round18`), without a sound card. The tests
of the five defects were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | The default is applied to the instruments of an imported MIDI file and to the built-in templates. |
| D2 | The names in the row are cut short, and become numbers when nothing of them is left; the full name is in the tooltip. 21 inserts do not widen the window. |
| D3 | Linked folders are looked into; a link that points back up ends. |
| D4 | A file that cannot be read is passed over, and counts as missing. |
| D5 | After a change with the keyboard the focus is on the name of the insert that is shown. |
| F52 | "Load sound..." and "Remove sound" in the window of the sampler and, for the pad that is shown, of the drum machine; or drop a file on the window, for a pad on its name. Audio is copied to the session; .sfz and .sf2 stay where they are. Kept with the session, its templates and imported tracks; part of "Locate missing files" (that and SF2 not tested here). A `.song` cannot hold them (that it says so was only read). |
| F53 | Dragging the pencil along a row puts a hit on each step of the grid, in one undo step; places that are taken are left alone. No lines over several rows. |
| F54 | "Store map...", the stored maps and "Delete stored map" in the menu of the rows; imported tracks bring their map. No map files. |
| U52 | "Group" in the inspector of the track. A track in more than one group shows "Several". |
| U53 | "Export...", "Import..." and "Export as text..." in the key commands (the file dialogs are not tested). |
| U54 | "Pin" on each entry of the start page. |

After the round, a security review of the change found that the SF2 reader followed the indices in a damaged file without
checking them; as a session can now name such a file, that could be used against whoever opens it. The indices are checked now:
of 30,000 files damaged on purpose, the earlier reader left its memory with 871 and the present one with none. Sizes in the file are held to its length. Names that come
from a session are no longer read as markup in the labels and tooltips of the console and the plug-in windows.
