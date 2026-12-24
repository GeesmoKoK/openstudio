# Audit, round 2

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Tree of 2026-12-22 at about 12:33. It was being edited during the audit; line numbers were re-checked at the end.
No tests were run (nothing was built). Unless a line says "test" or "screenshot", a verdict comes from reading code.

## Part A. Round 1 fixes

### F1. MIDI links

| # | Criterion | Verdict | Evidence |
|---|---|---|---|
| 1 | Volume offers learn | met | A right click on the fader is ignored by it (`src/ui/mixer/controls.cpp:276`), reaches the strip and opens the channel menu (`mixer.cpp:550`, `1068`). |
| 1 | Pan offers learn | met, only through the strip menu | `mixer.cpp:1068`. A right click on the pan control itself changes the pan mode (`mixer.cpp:156`). |
| 1 | Send level offers learn | met | `mixer.cpp:982` |
| 1 | Plug-in parameter offers learn | **partly** | Only continuous knobs of the generic editor (`plugin_editor.cpp:527`). No menu on toggles, choice boxes, Mix knob (`:455`) or graph nodes. A VST3 with its own window never shows the generic editor (`main_window.cpp:307`), so none of its parameters can be linked. |
| 2 | CC moves the parameter, control follows | met in the document (test `arrange_test.cpp:376`); the widget following is code only | `midi_links.cpp:74-96` |
| 3 | Remove; survives reopening | met (test `arrange_test.cpp`, `testControl`, save and reopen) | `midi_links.cpp:67-72`, `extra.midiLinks` |

Not covered: track list and inspector controls offer no link. Real MIDI input was not tried.

### F2. Automation writing

| Control, on a track with no lanes | Verdict | Evidence |
|---|---|---|
| Mixer volume | met (code) | `engine_bridge.cpp:39-44`, `process.cpp:91-137`, `build.cpp:570` |
| Track-list volume | met (code), no test | same path; the drag ends with `endMerge` |
| Inspector volume, Write and Latch | met (code), no test | same path |
| **Inspector volume, Touch "while held"** | **not met** | see below |
| Send level, insert parameter | met for built-ins (engine test `core_tests.cpp:539` onwards, through `touch`; app test in Latch through MIDI only) | `engine.cpp:372`, `process.cpp:138-150`, `213` |
| Parameter in a VST3's own window | not met (PARITY says so) | |
| Read reproduces it | met (code); no test plays back a send or insert lane | `process.cpp:101-110`, `213-214` |

**Inspector breaks Touch.** The inspector edits volume, pan and send level with merge keys `ivol`, `ipan`, `isend`
(`inspector.cpp:157`, `158`, `238`) and never calls `endMerge`. `Doc::inGesture()` therefore stays true, and
`engine_bridge.cpp:44` stops the let-go timer: the parameter stays "touched" until some other gesture happens to end, so
Touch behaves like Latch. The same keys make later inspector changes, even on another track, join one undo step.
`mix.nudge` (Ctrl+Up/Down in the mixer) has the same missing `endMerge`.
Acceptance: after one inspector change in Touch during playback the parameter returns to the lane within 0.5 s; changes
on two tracks are two undo steps.

**Writing cancels arrange drags.** Each written batch changes the document (`state.cpp:538`, `amend`), and the canvas
drops the gesture in progress on any document change it did not make (`canvas.cpp:56`). While Latch or Write is writing,
moving or trimming an event is cancelled under the mouse. Not reproduced, code only.
Acceptance: an event drag made while automation is being written finishes, and the written points are kept.

### F3. Lossy export

| Criterion | Verdict | Evidence |
|---|---|---|
| Mix to MP3 at a chosen bit rate | met (test `testEncoders`, decoded by ffmpeg) | `dialogs.cpp:464-486` |
| Stems to MP3 | met (code), no test | `dialogs.cpp:478-484` |
| Same range, loudness and tail as WAV | met (code): the WAV render does them and is then encoded. The test uses no tail and no loudness match | `dialogs.cpp:471-472` |
| Standard players open it | met for ffmpeg only | |

**A file can be replaced without asking.** The overwrite question checks the typed path (`dialogs.cpp:536`), but the
encoded file is `completeBaseName() + extension` (`:480`). With MP3 chosen, a name then typed or picked as `song.wav`
overwrites an existing `song.mp3` silently, and `mix v1.2` is written as `mix v1.mp3`.
Acceptance: the question names the file that will really be written; a dot in the name is kept.

### U1. Drop effects on mixer and inspector

| Criterion | Verdict | Evidence |
|---|---|---|
| Strip appends (FX, bus, master) | met (test on track and master, `mixer_editors_test.cpp:209-211`; bus and FX same code) | `mixer.cpp:857-875` |
| Position in the insert list | met (test `:210`) | `mixer.cpp:862` onwards |
| Inspector adds to the track | met (code), **no test** | `inspector.cpp:30-51` |
| One undo step | met (test on strip; inspector code) | |

The inspector accepts an effect on a VCA (`inspector.cpp:42`, `state.cpp:410` onwards), which the mixer refuses.
The channel overview accepts no drop (not part of the criteria).

### U2. Detached windows

| Criterion | Verdict | Evidence |
|---|---|---|
| Each to a resizable window and back | met (test `arrange_test.cpp`, `testPanels`) | `main_window.cpp:256` onwards |
| Both at once | met (test) | |
| Shortcuts work there | met (code); the test only checks that the window has actions, no key is pressed | `main_window.cpp:269` |
| Closing re-docks or hides | met (test) | |

### U3. Ruler zoom

| Criterion | Verdict | Evidence |
|---|---|---|
| Arrange ruler, vertical drag | **partly** | Works in the lower 20 px. The top 14 px start a loop-range drag instead (`globals.cpp:206`, `260`); the test drags at y=24 only. |
| Time under the press stays fixed | met (test), except when clamped at the start | |
| Editor ruler | **partly**: note and drum yes (test `mixer_editors_test.cpp:353`), **audio editor no** | `audio_view.cpp:267` only seeks |
| Click still positions the cursor | met (test) | |

## Part B. New differences

### F4. Plug-in presets exist only inside the session where they were saved
**Reference.** Store Preset puts it in the user library in the Browser, offered in every instance's preset list; insert
chains can be stored as FX Chains. MANUAL/Mixing_Topics/Effects_Signal_Routing.htm
**OpenStudio.** `savePresetAs` writes into the project, `extra.pluginPresets` (`plugin_editor.cpp:376-385`). Nothing
writes a user library; there is no chain or track preset (only copy between channels of the same session).
**Impact.** A vocal compressor setting saved today is not there in the next song.
**Acceptance.** Save a preset, create a new session, insert the same plug-in: the preset is listed and loads the same
values. It survives restarting. Presets already stored in a session still appear.

### F5. No pre-roll
**Reference.** Pre-roll plays a chosen number of bars before the position and records from it; it combines with
count-in and auto punch. MANUAL/Recording_Topics/Activating_Recording.htm
**OpenStudio.** The engine honours `preRollSeconds` (`engine/core/build.cpp:629`, `process.cpp:43`), but no file in
`src/` sets it; there is only count-in (`arrange/commands.cpp:115`) and punch.
**Impact.** Punching in a line means moving the cursor back by hand and watching for the entry point.
**Acceptance.** A pre-roll toggle with a length in bars, saved in the session: recording from bar 9 with 2 bars starts
playing at bar 7 and the take starts at bar 9.

### F6. A session cannot be saved as a template
**Reference.** File > Save as Template; it then appears among the user templates of the new-document dialog.
MANUAL/Pages_Topics/Start.htm
**OpenStudio.** Templates are a compiled list (`shell/session.cpp:19`); no command stores one.
**Impact.** The studio's usual tracks, buses, inserts and routing are rebuilt each time, or an old song is reopened and
risks being saved over.
**Acceptance.** "Save as template" with a name; it shows on the start page, and creating from it gives an untitled session
with the same tracks, inserts, sends and routing and no events. User templates can be deleted.

### U4. No fade-curve handle on the event
**Reference.** A box in the middle of a fade is dragged up or down to bend the curve; Shift edits length and curve
together. MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm
**OpenStudio.** The canvas has only the length handles (`canvas.cpp:424`, `706`); the shape is a list in the inspector
(`inspector.cpp:280`).
**Impact.** Shaping a fade by eye and ear on the waveform is not possible.
**Acceptance.** A selected event with a fade shows a mid-curve handle; dragging it changes the curve continuously, drawn
and heard, as one undo step.

### U5. No "add several tracks" dialog
**Reference.** Add Tracks (key T) sets type, name, count, colour, format, FX chain, input and output, with ascending
inputs and outputs. MANUAL/Recording_Topics/Audio_Tracks.htm
**OpenStudio.** Each command adds one track with fixed settings (`arrange/commands.cpp:374-389`).
**Impact.** Preparing eight inputs for a band means adding eight tracks and then naming and routing each.
**Acceptance.** One dialog creates N tracks of a type with numbered names, mono or stereo, consecutive inputs and a
chosen output, as one undo step.

### U6. No alternative tool on a held modifier
**Reference.** With the Arrow tool, holding Ctrl/Cmd gives a chosen second tool; with Range, Split, Eraser or Mute,
holding Alt gives back the Arrow. MANUAL/Editing_Topics/Arrange_View_Mouse_Tools.htm
**OpenStudio.** The press handler uses only the selected tool (`canvas.cpp:527`); tools change only by selecting another
(`arrange/commands.cpp:129-131`).
**Impact.** Constant trips between Arrow, Range and Split with the toolbar or number keys.
**Acceptance.** A selectable alternative tool is active only while Ctrl is held with the Arrow (cursor shows it); Alt with
Range, Split, Erase or Mute acts as Arrow. Existing Ctrl+Alt slip and Alt copy and stretch gestures keep working.

Seen and not written up: Event FX (effects on one event, MANUAL/Editing_Topics/Track_and_Event_Inspectors.htm) has no
counterpart. The mixer output selector was crushed to a few pixels in the docked console at 1480x900 and 1920x1080; it
was fixed in the tree during this audit (screenshot confirms).

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Missing: "gain envelope exists in the engine but has no editor" | Wrong. The audio editor draws it with the pencil and has "Clear gain envelope" (`audio_view.cpp:67`, `161`, `283`), and the arrange canvas shows it (`canvas.cpp:325`). No test: belongs under Untested. |
| Missing: "step recording" (with "Nothing in the program pretends otherwise") | The feature is indeed missing, but the note editor has a "Step" button (`editors.cpp:42`, `134`) that only draws a highlight (`note_view.cpp:176`); nothing enters notes with it. `Session::held` is never used. |
| Tested: Global "arranger sections" | No test edits a section; `arrange_test.cpp:261` only shows the lane, `format_test.cpp` only reads regions from files. |
| Tested: Automation "off" | No test sets Off. |
| Tested: Hardware "mute" | No test links mute. |
| Tested: Export "stems as WAV, FLAC" | Only the engine's WAV stems are tested; FLAC stems and the app's stem export are not. |

"Sound preview in the browser" was listed as missing at the start of the audit although it existed; it has since been
moved to Tested, with a test.
