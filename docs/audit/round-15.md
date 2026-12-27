# Audit, round 15

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round15`, build `build-audit`; all 61 ctest entries passed. "Run" means a probe of mine
(`tests/probe.cpp`, `tests/probe_b.cpp`, offscreen, synthetic events, offline engine or the null driver); "Test" means
the copy's own tests cover it; "Code" means reading only. Line numbers are those of the copy.

## Part A. Round 14 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 unseen automation points | Partly | Test for hidden tracks; a closed folder still loses them (D2 below, run) |
| D2 Doc::cancel in the arrange view | Met | Test, code |
| D3 undo clears the selected points | Met | Test |
| D4 colour goes with the take | Met | Test; run: four Next and two Previous, a painted event stays painted, layers stay 3 |
| D5 Escape in the editors | Partly | Run: it also undoes earlier edits (D1) and only half of a drag (D4). Audio editor: code only |
| D6 | Met | Test |
| F40 Alt during a gain drag | Met | Run: Alt pressed and released half way with two events, one undo restores both |
| F41 range by transients | Partly | Run: fine with nothing selected; stuck on a looped event (D3) |
| F42 mix without Main's effects | Met | Test, code; stems with it not run |
| U40 waveform height | Met | Test |
| U41 count-in beats left | Met | Run: 4/4, two bars, 6/8, 3/4 at bar 2, stop during the count-in |
| U42 macro bar | Met, minor defects | Run: 40 macros keep the window width and the overflow menu works; key tooltip follows; see D5 |

### Defects, worst first

**D1. Escape in the note editor can wipe earlier nudges, with no redo.**
Run: in the note editor nudge a note three times (Alt+Right, start 1 to 4), wait 1.5 s, press on empty grid, drag a
selection box, press Escape. The note is back at 1, the whole "Nudge notes" step is gone and Redo is not available.
The same happens pressing on the note and hitting Escape before moving. Cause: the nudge merges under
`note.nudge.<clip>` (`src/ui/editors/editors.cpp:375`) and stays open; the note view's press does not close it (its only
`endMerge` is on release, `src/ui/editors/note_view.cpp:468`); Escape then calls `cancel()` for whatever gesture is open
(`note_view.cpp:478`). Code only: an edit merged from elsewhere during a press that changed nothing would go the same way.
Acceptance: Escape removes only what the current press changed; after a press that changed nothing, the undo list and
the notes are as before the press, in both probes above.

**D2. Delete removes automation points inside a closed folder.**
Run: put a track with three volume points in a folder, box two of them, close the folder (`folderCompact` COLLAPSED):
no row of the track is left, two points stay selected, and Delete leaves one point of three. `pointsShown()`
(`src/ui/arrange/state.cpp:788`) asks `away()` (hidden and filtered tracks, line 257), not the collapsed folders the view
leaves out. Acceptance: with the folder closed, Delete and Cut do not touch those points.

**D3. Tab to the next transient stops after the first pass of a looped event.**
Run: a 1 s file with two hits in a 3 s event with looped content; four Shift+Tab all give the range 0..1.00008 qn and
never reach the hits of the repetitions. `toTransient` (`src/ui/arrange/state.cpp:273`) places transients with
`ops::heardAt`, which does not repeat the loop source (strip silence does). Acceptance: each repetition's hits are
reached, forwards and backwards.

**D4. A note drag begun right after typing in a field is cut in two, so Escape restores only half.**
Run: change the velocity in the editor's field, at once press a note and drag, pause more than half a second, drag on,
Escape: the note goes from 1 to 4 and Escape leaves it at 2, not 1. The field's 500 ms timer calls `endMerge()` with no
key (`src/ui/editors/editors.cpp:195`), closing the drag's gesture. Acceptance: Escape returns the note to 1, and the
drag is one undo step.

**D5. Macro bar: "&" disappears from names and the overflow arrow is hard to see.**
Run: a macro named "number 0 & more" is drawn as "number 0  more" (`src/ui/shell/bars.cpp:242` passes the name to
`addAction` unescaped; code: Tools > Macros does the same). With 40 macros the extension button is there and works, but
its arrow is drawn about (46,48,48) on (31,34,33). Acceptance: the name shows as typed; the arrow is as legible as the
other icons.

## Part B. New differences

### Functional

#### F43. A channel chosen as a track's input records silence
**Reference.** MANUAL/Recording_Topics/Audio_Tracks.htm: besides hardware inputs, instrument outputs and bus channels
can be picked as the input of a stereo audio track, to record them again.
**OpenStudio.** Run: the console input menu offers other channels (`src/ui/mixer/mixer.cpp:1077`). With one playing
track (meter 0.471) set as the input of an armed audio track, the take is all zero bytes (a hardware-input take in the
same probe is not), and the track's meter stays at 0.000 with monitoring off and on. The engine only uses the source to
order the graph (`engine/core/build.cpp:211`); monitoring and capture handle `inKind == 1`, hardware, only
(`engine/core/process.cpp:309`, `:653`). Searched `inKind` in `engine/core`: no audio path for 4.
**Impact.** Printing a bus, an instrument or an effect return looks set up and yields an empty take.
**Acceptance.** With a track or bus as input, monitoring makes it heard on the recording track and the take holds the
source's signal, aligned with it.

#### F44. Punching in leaves hard cuts, no automatic crossfade
**Reference.** MANUAL/Recording_Topics/Activating_Recording.htm: audio punched in, by Auto Punch or by hand, is
crossfaded at both edges with the event already there; the fade is very short and editable.
**OpenStudio.** Run: auto punch from 2 to 4 qn over an 8 qn event leaves three events (0..2, the take 2..4, 4..8) with no
fade on any. `takeRecorded` erases the range under the take (`src/ui/arrange/state.cpp:864`, `ops::eraseRange`,
`src/ui/arrange/ops.cpp:348`, which also drops the fades at the cut) and adds the take without fades. Manual punch: same
function, code only.
**Impact.** Clicks at punch points, fixed by hand on every punch.
**Acceptance.** After a punch over audio there is a short crossfade (around 10 ms) at both edges, editable like any
other; recording on empty space is unchanged.

#### F45. A pre-fader send ignores the channel pan and cannot be tied to it
**Reference.** MANUAL/Mixing_Topics/Effects_Signal_Routing.htm, Channel Pan Lock: by default the pan of a bus, cue or
effects send follows the channel's pan; it can be unlocked per send or per channel.
**OpenStudio.** Run: a mono track panned hard left (dry L 0.667, R 0.000) with a pre-fader send to an effects channel
and its fader down gives L 0.471, R 0.471. A pre-fader send taps before the pan and uses only the send's own pan
(`engine/core/process.cpp`, `doSends`, `srcCh = nd.nch`). The lock that exists is for cue sends (`followMain`,
"Lock cue send to the main mix"); searched `followMain`, `pan lock`: nothing for effects or bus sends.
**Impact.** Headphone and effect balances built pre-fader come out centred unless each pan is copied by hand.
**Acceptance.** Effects and bus sends follow the channel pan by default, pre-fader too; unlocking gives the send its
own pan; old sessions keep sounding as they did.

### UI

#### U43. Track header and inspector cannot choose, or even name, a channel input
**Reference.** MANUAL/Recording_Topics/Audio_Tracks.htm: the input is chosen from the track column, the console or the
inspector, and the list includes instrument outputs and buses.
**OpenStudio.** Run, after setting another track as the input: the track header reads "TRACK", the inspector's Input box
is empty, the console button reads "Channel" without saying which. `inputChoices` lists only None and hardware inputs
(`src/ui/arrange/state.cpp:241`); the header falls back to the raw code (`tracklist.cpp`, `now = code`).
**Impact.** The routing cannot be read or set where recording is prepared. Do it with F43.
**Acceptance.** All three places offer the same channels and show the chosen channel's name.

#### U44. No command search (Find Command)
**Reference.** MANUAL/Fundamentals_Topics/Key_Commands.htm: Ctrl+K opens a search for any command by name or keyword
and shows its shortcut.
**OpenStudio.** Run: no registered command has Ctrl+K or is a command search ("Find a channel" on Ctrl+F is for
channels). Code: the Key commands dialog has a search box but only assigns keys; it connects no activation that runs the
command (`src/ui/shell/dialogs.cpp`, `createKeyEditor`). Searched `Key_K`, `Ctrl+K`, `palette`, `findCommand`.
**Impact.** Commands without a key are found by walking menus.
**Acceptance.** Ctrl+K opens a field; typing filters all commands with their keys; Enter runs the highlighted one;
Escape closes.

#### U45. Main has no clip counter
**Reference.** MANUAL/Mixing_Topics/Metering.htm: a counter above Main's meter turns red on clipping and counts how many
times it happened; a click or moving the Main fader resets it.
**OpenStudio.** Run: with Main driven to +3.0 dB the strip shows a red bar and the peak figure, no count. `Meter` keeps a
boolean `clip_` (`src/ui/mixer/controls.cpp:342`, cleared at `:345`); searched `clipCount`, `clip_` in the mixer.
**Impact.** After a pass there is no telling one over from hundreds.
**Acceptance.** Main shows the number of clips since the last reset, reset by clicking it or moving its fader.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Recording: "input selector on the track and in the inspector" | Hardware only; the console's channel inputs record silence (F43, U43) |
| Arrange: "a range from transient to transient" | Not across the repetitions of a looped event (D3) |
| Arrange: "several automation points selected, moved and deleted together" | Also deletes unseen ones in a closed folder (D2) |
| Missing | Add the punch crossfade, send pan lock, command search and clip counter until built |

## Not checked
- Real audio devices, VST3 plug-ins, a physical controller (also: a controller moving during a drag).
- Escape in the audio editor, lanes, ramps and erasing; stems with "without Main's effects", lossy formats and FLAC with
  it; count-in with tempo changes or with pre-roll and punch together; macros that edit or delete macros while running.
- Code only, not part of round 14: Cut with only automation points selected does not remove them.
- Probe and test runs on unsaved sessions write takes to `/tmp/trk_*.wav`; they were left there.

## Outcome (2026-12-27)

The five defects and the six differences were checked in the code; the manual pages were not opened a second time. All are
done and tested (`testRound15` in `tests/arrange_test.cpp`, run as `arrange_test round15`), without a sound card. The tests
of D1 and of the place of the take in F43 were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1, D4 | A press in the note or audio editor closes the step before it, and the timer of the note fields closes only its own. |
| D2 | A closed folder lets go of the points of the tracks in it. |
| D3 | Every time round of a looped event counts, also reversed (this last one is not tested). |
| D5 | "&" shows in the macro bar and in Tools > Macros; the overflow arrow is drawn in the colour of the icons. |
| F43 | An audio track can take in another channel, after its fader: monitoring, level, and a take in its place whatever plug-ins are before it or on Main. A soloed track lets its source be heard through it. A source that is muted gives silence. Channels that hear the track are not offered. |
| F44 | Audio that goes on past an edge of the take keeps 10 ms under it, with an automatic crossfade. Tested with the message that ends a take, not with a whole punch. |
| F45 | New sends to effects channels and buses follow the pan of the channel, also before the fader; right-click > Pan > "Follow the channel" ties and frees one, and giving it a pan frees it. There is no command for all the sends of a channel. Sends of old sessions stay as they were. Pan automation and the dual and stereo pan modes were not tested with it. Not written to `.song` or DAWproject. |
| U43 | Track header, inspector and console offer the channels and show the name of the one chosen. |
| U44 | Tools > "Find a command..." (Ctrl+K). |
| U45 | Clip counter under the fader of Main; a click or its fader sets it to 0. Overs less than 150 ms apart count as one. |
