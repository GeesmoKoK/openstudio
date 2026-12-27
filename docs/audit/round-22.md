# Audit, round 22

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round22`, build `build-audit`; 67 of 67 ctest entries passed (without `rtmidi`).
"Run" means a probe of mine: `tests/probe.cpp` (engine alone, organ, offline), `tests/probe2.cpp` (null audio driver and a
fake MIDI driver), `tests/probe3.cpp` (`ops::followBeats` alone) or `testProbe22` at the end of this copy's
`tests/arrange_test.cpp` (`arrange_test p22`, offscreen window). The first three were built by hand with `tmp/build.sh` and
`tmp/build3.sh`; `CMakeLists.txt` is untouched. "Test" means the copy's own tests; "Code" means reading only. Line numbers
are those of the copy.

## Part A. Round 21 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 notes gone or muted let go, D3 replace recording, D10 volume box | Met | Test, Code, not probed further |
| D2 writing into a later pass | Met, one side effect | Test. Run: double-click on a repeat stacks a second note: D10 |
| D4 release where the note went | Partly | Test. Run: fails with overlapping notes of one pitch: D11 |
| D5 overdub and count-in | Met | Test |
| D6 controllers at the start of the take | Partly | Test. Run: lost in later loop passes, pitch wheel lost: D4 |
| D7 files seen through links | Partly | Test for the file case. Run: a folder that reaches a used file through a link is now renamed: D3 |
| D8 view held during ruler drags | Met | Test, Code |
| D9 clock switched during play | Partly | Test for on and off. Run: change of port: D9 |
| F61 range in the audio editor | Partly | Test. Run: cuts locked events: D2 |
| F62 tempo track from audio | Partly | Test. Run on `followBeats`: D5, D6 |
| F63 send dragged | Partly | Test. Run: D7, D8 |
| U61 K scales, U62 peak hold | Met | Test, Code |
| U63 ruler in time code and samples | Met | Test, Code |

### Defects, worst first

**D1. A sustain pedal that is down when playback stops, or when its part ends, leaves the notes ringing for good.**
Run: organ, a note of 0.5 s, CC 64 = 127 at 0.25 s and 0 at 4 s. Stop at 2 s: peak 0.293 still there 12 s later (without
the pedal events: 0.000). Same part trimmed to 1 s (the release falls outside): still 0.293 after 12 s of playing. Stop,
then play again from after the release: 0.293. A take stopped with the pedal down ends this way (D4 run, take 1: 127 and no
0). The panic of stop, pause and seek sends only note-offs (`engine/core/process.cpp:411-421`); the instrument holds them
while its pedal is down (`engine/dsp/src/inst.h:25`) and nothing lifts it. No command of the program silences it.
This is not one of the round 21 fixes; it was found while trying them.
Acceptance: stop, pause, seek and the end of a part lift the pedal (CC 64 = 0 on the channels that had it down), and a
take that ends with the pedal down gets the release.

**D2. Delete, split and mute of a range in the audio editor ignore "Lock events".**
Run: locked event of 8 quarters, range over quarters 2 to 4, `audio.range.delete`: two events remain, 0 to 2 and 4 to 8,
both still marked locked. The arrangement refuses the same (`arrange/ops.cpp:310`, `:449`). `cutOut` calls `sliceClip`
without looking (`editors/audio_view.cpp:96`, `:221`). Split, mute and the editor's Split tool take the same path (Code).
Acceptance: a locked event is not cut, muted or shortened from the editor, and a message says why.

**D3. A folder can be renamed or trashed although the session reaches a file inside it through a link.**
Run: session source `lib/pack/samples/kick.wav`, `samples` a link to `lib/elsewhere`. Rename the folder `pack` in the Files
tab: it is renamed, no question, and the session's path no longer exists. `usedIn` now compares only canonical paths
(`shell/browser.cpp:343-346`), which lie outside the folder; the plain path, which the earlier code compared, does not count
any more. Trash goes through the same `holdsSession` (`:349`, `:369`; Code).
Acceptance: a source counts when either its plain or its canonical path lies in the folder.

**D4. A pedal held across a loop wrap is missing from the following takes.**
Run: loop of 2 s, loop recording, pedal down in pass 1 and never lifted: take 1 has CC 64 = 127, takes 2 and 3 have no
event at all. At each stop the messages before it are thrown away (`engine/core/record.cpp:138`), so the next take start
(`:86-97`) has nothing to carry. The same for a key held across the wrap: take 4 has the note, take 5 has no note. A pitch
wheel moved during the count-in and held is also not written (only `0xB0` is kept).
Acceptance: what is held at a wrap (pedal and other controllers, bend, keys) is at the start of the next take.

**D5. "Tempo track from the audio": with a short lead-in the first attack is not put on a bar line.**
Run (`followBeats`): beats at 120 BPM from 0.7 s in an empty song: the first beat lands on quarter 1.037, beats 2 to 4 are
off too, and the first bar gets 88.9 BPM. The nearest bar line is then the start of the song, where nothing can be moved
to (`arrange/ops.cpp:1233-1243`: with `q0` 0 the first beat is never fitted). With 1.3 s of lead-in it is right. An
imported take at the start of the song with half a second or so of silence is this case.
Acceptance: the first attack falls on a bar line (here the next one) or a message says it cannot.

**D6. Tempo changes already inside a bar stay, so the beats of that bar are off.**
Run (`followBeats`, per bar): song with a change at quarter 10, beats at 100 BPM from 2 s: the bar lines are right, but
the change at 10 remains (120 before it, 85.7 after), and the beat of quarter 10 falls at quarter 10.29.
Acceptance: the tempo points between the first and the last followed beat are replaced by one per bar (or beat).

**D7. Moving a send with Alt throws away its automation.**
Run: send with a level lane, Alt-drag to another channel: the source has no lane, the target has the send and no lane.
`dropSend` copies the send and then `removeSend` erases the lanes (`mixer/mixer.cpp:938-944`, `mixer_ops.cpp:248-261`).
Acceptance: a moved send takes its lanes with it (renamed to the new send).

**D8. A send dropped on a channel that already sends there is added a second time.**
Run (`copySend`): the target ends with two sends to the same bus, so it feeds it twice. `mixer_ops.cpp:248-256` only
refuses loops.
Acceptance: the existing send takes the dragged settings, or the drop is refused with a message.

**D9. Changing the MIDI clock port during playback sends no stop, and no start to the new port.**
Run: playing with clock to port A, then port B: A gets nothing more (no `FC`), B gets clocks without position or
"continue". Then "none": no `FC` anywhere. `clocked` stays true across a port change, and the port is replaced before the
audio thread can send a stop (`engine/core/engine.cpp:347-354`, `disk.cpp:290`, `process.cpp:681`).
Acceptance: the old port gets "stop", the new one position and "continue".

**D10. Double-click on a repeat of a looped part stacks a second note on the first.** (low)
Run, note and drum editors: note at quarter 1, part looped, arrow double-click on its repeat in the third pass: the content
has two identical notes at quarter 1. The hit test sees only the first pass, so the repeat reads as empty space
(`editors/note_view.cpp:508-510`). By reading, a single click with the pencil does the same.
Acceptance: a repeat answers like its note (double-click deletes) or at least nothing is added over it.

**D11. Changing Transpose while two notes of one pitch overlap still hangs one.** (low)
Run: two part notes of pitch 60 (quarters 0 to 8 and 2 to 4), transpose set to 3 before the second starts: 0.293 after
both ended (with 0: 0.000). `rt.sent` holds one destination per key and channel (`engine/core/process.cpp:384-403`).
Acceptance: every started pitch is released.

## Part B. New differences

The manual pages were read through a fetch tool that returns a condensed text. None of the six is under Missing, Untested
or out of scope in PARITY.md.

### Functional

#### F64. A group cannot link inserts or sends
**Reference.** MANUAL/Mixing_Topics/Groups.htm: inserts added or changed and send changes apply to all channels of a group,
and Inserts and Sends are among the attributes that can be linked or not.
**OpenStudio.** Code: the group options offer Active, Level, Pan, Mute, Solo, Record arm, Monitoring, Polarity and
Selection (`mixer/mixer.cpp:1186`); `groupParam` knows no insert or send (`mixer_ops.cpp:48-53`). Not run.
**Impact.** A drum or choir group gets each new send and plug-in channel by channel.
**Acceptance.** Two more group attributes; with them on, adding, removing and setting a send (and adding or removing an
insert) applies to the members, Alt for one only, one undo step.

#### F65. An insert cannot be moved to another channel
**Reference.** MANUAL/Mixing_Topics/Effects_Signal_Routing.htm: dragging an insert to another channel copies it; with Shift
held it is moved.
**OpenStudio.** Code: across channels `dropInsert` only ever calls `copyInsert` (`mixer/mixer.cpp:948-963`); the drag
passes only the Ctrl state (`:110`), Shift is not looked at. Not run.
**Impact.** A plug-in put on the wrong channel is copied and then removed at the source by hand.
**Acceptance.** Shift-drag moves the insert with its settings and automation, one undo step.

#### F66. No "Snap event end"
**Reference.** MANUAL/Editing_Topics/Events.htm: a snap option makes the end of a moved event snap as well as its start.
(The same list has snapping to the loop locators.)
**OpenStudio.** Code: a move snaps only the start of the grabbed event (`arrange/canvas.cpp:778`,
`arrange/state.cpp:185-188`); the snap switches are relative, events, and markers and cursor (`commands.cpp:209-211`).
Not run.
**Impact.** Butting a take against the one that follows it needs zooming or a nudge.
**Acceptance.** A switch in the Snap menu; with it on, whichever end of the moved event is nearer to a target wins.

### UI

#### U64. No meter that shows peak and RMS together
**Reference.** MANUAL/Mixing_Topics/Metering.htm: console meters offer Peak or Peak/RMS, the latter showing both at once.
**OpenStudio.** Code: Peak, RMS or LUFS, one at a time (`mixer/mixer.cpp:1268-1271`, `mixer/controls.cpp` `Meter::feed`);
only the K scales of Main draw average and peak together.
**Impact.** Choosing between seeing clipping headroom and seeing loudness while mixing.
**Acceptance.** A "Peak/RMS" entry: RMS as the bar, peak as a second bar or line, on all channels.

#### U65. No "Remove all" for the inserts or sends of a channel
**Reference.** MANUAL/Mixing_Topics/Effects_Signal_Routing.htm: the insert rack's menu removes all inserts.
MANUAL/Mixing_Topics/The_Console.htm: a send's menu removes all sends, also of grouped channels.
**OpenStudio.** Code: the insert and send menus remove one (`mixer/mixer.cpp:998-1036`, `:1090-1112`); searched
`remove all`, `all sends` in `src/ui/mixer`, nothing.
**Impact.** Clearing a channel taken over from another song is one menu per slot.
**Acceptance.** "Remove all inserts" and "Remove all sends" in those menus, for the selected channels, one undo step.

#### U66. The gain envelope of an event cannot be bypassed
**Reference.** MANUAL/Editing_Topics/Clips_and_Clip_Gain_Curves.htm: the gain curve has a bypass, to compare with and
without it, saved with the session.
**OpenStudio.** Code: the editor only has "Clear gain envelope" (`editors/audio_view.cpp`, `audio.gain.clear`); the engine
reads the points with no flag (`engine/core/build.cpp:488-493`).
**Impact.** To hear what the levelling of a vocal does, it has to be cleared and undone.
**Acceptance.** A switch in the audio editor; bypassed, the event plays without it, the curve is drawn dimmed and kept.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Arrange: "files renamed, filed and put in the trash" | Folder with a link to a used file (D3) |
| Global: "a tempo track taken from a performance" | Short lead-in (D5), old tempo points (D6) |
| Editors: "a range marked in the audio editor" | Cuts locked events (D2) |
| Mixer: "a send dragged onto another channel" | Automation lost on move (D7), doubled send (D8) |
| Hardware control: "also round a loop and when switched during play" | Change of port (D9) |
| Recording: "loop takes" | Held pedal and keys missing from later passes (D4); pedal stuck after stop (D1) |
| Missing | Add group links for inserts and sends, moving an insert, snap event end, Peak/RMS, remove all, gain envelope bypass until built |

## Not checked
- Real audio and MIDI devices, VST3 plug-ins, a visible window. How VST3 instruments answer D1.
- D1 in a loop whose end cuts off the pedal release (by reading it stays down).
- Releases: MPE, channel remap or mask changed during a note, send-only MIDI tracks (read only or not at all).
- Take start with punch, several channels. MIDI clock with time code round a loop, or paused.
- Later passes: parts with a start offset, chords, painted drum hits, length drag, step input with Back.
- Tempo from audio through the command in 3/4, 6/8, swung or half-tempo material, with automation or MIDI on other tracks,
  or with the session changed while it runs.
- Send drag with narrow strips, folders, cue channels, groups, a scrolled console. K scales with LUFS or the overview.
  Ruler units at 96 kHz or across tempo changes beyond the copy's test.

## Outcome (2026-12-27)

The eleven defects and the six differences were checked in the code; the manual pages were not opened a second time. All
are done and tested (`testRound22` in `tests/arrange_test.cpp`, run as `arrange_test round22`), without a sound card or
MIDI devices. The tests of the eleven defects were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | Stop, pause, seek and the end of a part lift the pedal; a take that ends with it down gets the release. A pedal a player still holds is lifted and put down again, so the old notes end and the next ones are held. Two halves of a part split under the pedal go on over the cut. Playback that starts under a pedal has it down. Tried with the built-in synth, not with VST3 instruments. |
| D2 | A locked event is refused by every edit of the audio editor, with a message. |
| D3 | A source counts as inside a folder when its path goes through it, by any link, or when it really lies there. |
| D4 | Keys, controllers and bend held when the loop goes round are at the start of the next take. A key let go within a sixteenth of it is taken for the tail of the last note and left out. |
| D5 | Without a bar line before it to move, the first attack goes to the next one; if that takes a tempo outside 10 to 999, a message says so and nothing changes. |
| D6 | The followed beats replace the tempo changes between them. What is before and after stays. |
| D7 | A moved send takes its automation and its controller links with it. |
| D8 | The send that is there already takes the settings of the dragged one. |
| D9 | The old port gets "stop", the new one position and "continue". |
| D10 | Double-click on a repeat deletes the note, like on the note itself; the pencil adds nothing over it. |
| D11 | The first of the two notes ends where the second starts, if it would go to another pitch. |
| F64 | "Inserts" and "Sends" among the linked controls of a group, off by default: add, remove, settings of a slot or a send, and send level at its distance in dB. Alt for one channel only. Matched by plug-in or target. Pasted inserts, copies dragged onto a channel, the cue lock and the parameters of a plug-in are not shared. |
| F65 | Shift moves it, with settings, automation and controller links. |
| F66 | "Snap event end" in the Snap menu. "Snap to markers, loop and cursor" now includes the loop ends. |
| U64 | "Peak/RMS" in the meter menu: average as the bar, peak as a paler one behind it. |
| U65 | In the menus of both racks and as commands. The instrument stays. |
| U66 | "Bypass gain envelope" with the right button in the audio editor; the curve is drawn dashed and dimmed. |
