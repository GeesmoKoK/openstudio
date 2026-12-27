# Audit, round 24

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round24`, build `build-audit`; 69 of 69 ctest entries passed (without `rtmidi`).
"Run" means a probe of mine: `tests/probe.cpp`, `probe4.cpp`, `probe5.cpp` (engine alone, offline), `probe2.cpp`
(`ops::crossfadeRange`), `probe3.cpp` (`mix::sendLevel`, called as the inspector calls it) or `testProbe24` at the end of
this copy's `tests/arrange_test.cpp` (`arrange_test p24`, offscreen window). The probes were built with `tmp/build.sh`.
"Test" means the copy's own tests; "Code" means reading only. Line numbers are those of the copy.

## Part A. Round 23 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 no routing loop from "+ Send" | Met | Test, Code |
| D2 only what is held opens the next take | Partly | Run: record off and on is right; arm off and on loses what is held (D5) |
| D3 inspector racks use the console's operations | Met for the racks | Test, Code. Run: send level of a group (D6), Volume and Pan boxes (D4) |
| D4 pedal of part and player kept apart | Partly | Run: a pedal let go while the track is not armed stays "held" for good (D1) |
| D5 no delete past a looped part | Met | Code, not run |
| D6 caught end beats a grid line | Met | Test, Code |
| D7 overlapping pedals | Met on one channel | Test, Code (`build.cpp` compares the channel of the part) |
| D8 copied cue send follows its new channel | Met | Test, Code |
| F67 range crossfade | Partly | Test. Run: cuts off an event that goes on past a shorter one (D2) |
| F68 record offset | Partly | Test. Run: a negative MIDI offset drops short notes (D3) |
| F69 click to a track | Met | Test. Run: tempo change, 3/4 and a start off the song start give the expected clicks and accents |
| U67 "Editing" in groups | Met | Test, Code |
| U68 zoom to loop | Met | Code, not run |
| U69 group list | Met | Test, Code. Keyboard use not run |

### Defects, worst first

**D1. A pedal let go while the track is not armed is never forgotten, and the sustain then hangs through parts and Stop.**
Run: armed organ track with a part (pedal down at its start, up half-way, one short note). Pedal pressed and released
while armed: the part is silent after its lift. Pedal pressed while armed, track disarmed, pedal released, track armed
again: 0.29 still sounds long after the part's lift, and past the part's end after Stop and Play (silent in the control run).
Only a live message clears `rt.livePedal`, and live messages are read only while armed or monitoring
(`engine/core/process.cpp:494`). Since round 23 that bit swallows every lift of a part (`process.cpp:410`), and Stop puts
the pedal down again (`process.cpp:432` clears it only for a panic, for which the UI has no command).
By reading, "Instrument input follows the selection" does the same when another track is clicked with the foot down, as
does changing the input port or channel. A further press and release on the armed track clears it.
Acceptance: when a channel stops listening to live input, its player pedal is let go.

**D2. X with a range over the start of a short event on top of a long one deletes the rest of the long one.**
Run (`ops::crossfadeRange`, the call of `event.crossfade`): event "long" 0 to 10 s, event "drop-in" 4 to 6 s on top
(such overlaps come from nudging, which does not resolve them, `arrange/commands.cpp:467-473`). Range 3.5 to 4.5 s, X:
"long" is now 0 to 4.5 s; 5.5 s of it are gone, 4 s of which the drop-in never covered. The code treats every
neighbouring pair as a seam and trims the first to the range's end (`arrange/ops.cpp:501-509`), also when the first ends
after the second. Undo brings it back.
Acceptance: an event that reaches past the next one is not shortened (split, or left alone with a message).

**D3. With "Move recorded notes by" below zero, short notes at the start of a take vanish.**
Run, offset -120 ms: a note played and let go right after recording starts is missing from the take; a later one is
there. With offset 0 both are there. A note whose shifted end falls at or before the take start is discarded
(`engine/core/record.cpp:136`). By reading this is so for every loop pass, and for a downbeat hit held over from the
count-in: with a typical -10 ms, a drum hit shorter than 10 ms played on the downbeat is lost.
Acceptance: a note that was still down when the take opened, or played in it, is kept at position 0 with a minimum length.

**D4. The inspector's "Volume" and "Pan" boxes ignore the group; the fader beside them follows it.** (not from round 23)
Run: two tracks grouped with Volume and Pan linked, first selected; box set to -12 dB and pan to -50: the first changes,
the second stays at 0 dB, centre. Both boxes write one track (`shell/inspector.cpp:215`, `:218`).
Acceptance: the boxes go through `mix::setValue`, with Alt for one channel, as the fader does.

**D5. Disarming and arming again between two takes drops the key and pedal that are still held.**
Run: playing, record on, pedal down and a key held, track disarmed and armed again with both still held, another note,
then everything released. Take 1 has the held key and the pedal; take 2 has only the other note, no held key and no
pedal down. `armRun` changes on every disarmed block (`engine/core/process.cpp:753`) and everything stamped before is
thrown away (`:507`). Record off and on, by contrast, is right.
Acceptance: what is really held (key, pedal) opens the next take after arm off and on too.

**D6. A grouped send turned from the inspector loses the distance between the channels.** (low)
Run: sends at 0 and -6 dB, grouped; the first turned to -50, -100, -50, 0: the second ends silent. With one at the +10 dB
ceiling, up and down again leaves 10 dB of distance instead of 12. The inspector takes each step's own start as the base
(`shell/inspector.cpp:312`), the console the values at the start of the drag (`mixer/mixer.cpp:311-314`).
Acceptance: within one turn of the box the base stays that of its start.

## Part B. New differences

The manual pages were opened with WebFetch, which returns a condensed text. None of the six is under Missing, Untested or
out of scope in PARITY.md.

### Functional

#### F70. The timestretch mode cannot be chosen
**Reference.** MANUAL/Editing_Topics/Timestretching.htm: in the Inspector a track has a Timestretch mode, Drums, Sound,
Solo or Tape, which picks the algorithm (Tape changes the playback rate, so pitch follows tempo).
**OpenStudio.** Code: the engine registers three algorithms (phase vocoder, WSOLA, granular,
`engine/dsp/src/timestretch.cpp:175-177`), knows `REPITCH` (`engine/core/disk.cpp:148`) and reads `stretchAlgo` of a take
(`build.cpp:481`). Nothing in `src/ui` writes or shows it (searched `stretchAlgo`: only a default in the `.song` writer);
the inspector's "Tempo" offers only Follow, Stretch audio, Fixed in time (`shell/inspector.cpp:226`). Not run.
**Impact.** Drums and vocals are stretched with the default algorithm and the better suited ones cannot be reached.
**Acceptance.** A "Timestretch" choice on audio tracks (default, drums/granular, solo/WSOLA, tape/repitch), applied to the
events of the track, saved, one undo step.

#### F71. A groove cannot be taken from audio or from a part
**Reference.** MANUAL/Editing_Topics/Transient_Detection_and.htm: the quantize panel has a Groove mode; an audio event or an
instrument part dragged into it gives a groove, to which other material is then quantized.
**OpenStudio.** Code: the quantizer can follow a groove (`editors/midi_ops.cpp:114`) and the note editor looks one up by
`grooveId` (`editors/note_view.cpp:30-31`), but nothing in `src/` ever creates `grooves` or sets `grooveId` (searched both
and "extract"). Not run.
**Impact.** Tightening a bass or overdub to the feel of the drum take is a daily edit and has to be done by hand.
**Acceptance.** "Groove from selection" (note starts, or transients of an audio event, over its bars) and a way to choose it
so that Quantize follows it, for notes and audio events.

#### F72. No tape-style monitoring
**Reference.** MANUAL/Setup_Topics/Advanced_Options.htm: the option "Audio Track Monitoring Mutes Playback (Tape Style)"
silences what is on an audio track while that track is monitored.
**OpenStudio.** Code: the live input is added to what the disk plays (`engine/core/process.cpp:353-358`); no option
(searched "tape": only the delay's mode). Not run.
**Impact.** When overdubbing or re-taking a line, the singer hears the old take over the live voice.
**Acceptance.** An option, off by default: an audio track that is monitoring its input does not sound its events.

### UI

#### U70. No key in the transport
**Reference.** MANUAL/Arranging_Topics/Signature_Track.htm: beside the time signature the Transport has a Key button that
shows the key and sets it, for the session or for the section at the position.
**OpenStudio.** Code: the transport has tempo, signature and Tap but no key (`shell/bars.cpp:350-356`); a key can only be
set on the Key global track, hidden until switched on. Not run.
**Impact.** The key of the song is not seen or set from where tempo and signature are.
**Acceptance.** A button after the signature with the key at the position; a click sets it (the Key track's parser and edit).

#### U71. Tracks have no channel numbers
**Reference.** MANUAL/Setup_Topics/Advanced_Options.htm: "Show Channel Numbers in Tracks" labels every track with the number
of its console channel.
**OpenStudio.** Code: neither the track column (`arrange/tracklist.cpp`, painting) nor the console strips draw a number;
searched `channelNumber`, "channel number", `trackNumber`: nothing. Not run.
**Impact.** In a large session a track cannot be matched with its strip, or named to someone ("channel 14"), at a glance.
**Acceptance.** A switch in the options; the console position shown in the track header.

#### U72. Alt+click does not arm or monitor one channel alone
**Reference.** MANUAL/Recording_Topics/Audio_Tracks.htm: Alt-click on record enable arms that track and disarms all others;
Alt-click on monitor does the same for monitoring.
**OpenStudio.** Code: the track column does it for record arm, mute and solo, but its monitor button runs the plain command
whatever the modifiers (`arrange/tracklist.cpp:296-307`). In the console neither R nor the monitor button looks at Alt
(`mixer/mixer.cpp:301-308`, `:463`). Not run.
**Impact.** Moving from one instrument to the next while tracking takes a click to disarm and one to arm.
**Acceptance.** Alt+click on R and on monitor, in both places, leaves only that channel on.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Arrange: "a crossfade as long as a range over the seam" | Cuts an event that goes on past the next one (D2) |
| Recording: "recorded audio and notes moved by a set offset" | Negative MIDI offset drops short notes (D3) |
| Mixer: "groups in a list with their linked controls" | The inspector's Volume and Pan boxes ignore groups (D4) |
| Recording: "loop takes (with what is held ...)" | Arm off and on loses what is held (D5) |
| Missing | Add timestretch mode, groove extraction, tape-style monitoring, key in the transport, channel numbers, Alt for one-only monitor until built |

## Not checked
- Real audio and MIDI devices, VST3 plug-ins, a visible window.
- Pedal: MPE, channel remap, part delay, seek and pause (read only or not at all). Two parts of one track on different
  MIDI channels into an instrument that ignores channels: by reading, each still lifts for the others.
- Record offset for audio with punch and loop takes, tempo changes, layers, restart of the program (code only).
- Rendering the click with own sounds, a never-saved session, undo (copy's tests or code only).
- Range crossfade with audio parts, reversed and stretched events.
- Group list by keyboard, duplicate names, VCA from a group; inspector racks with folders, VCA members and Main.
- Snap event end, zoom to loop, double-click in the drum editor: code and the copy's tests only.

## Outcome (2026-12-27)

The six defects and the six differences were checked in the code; the manual pages were not opened a second time. All
held but U71, which was half right: the track header does show a number, the console strip did not. All are done and
tested (`testRound24` in `tests/arrange_test.cpp`, run as `arrange_test round24`) without a sound card or MIDI devices,
except for Alt+click on the monitor button of the track column, which shares its code with the console and was not
clicked by a test. The tests of the six defects were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | A track that is disarmed, or whose input or channel changes, lets go of the pedal its player held, and of the keys. They do not come back when it is armed again with the foot still down. |
| D2 | An event that goes on past the next one has no seam with it and is left alone; with no other seam a message says so. |
| D3 | A note moved to before the take opens it, with the length it was played. |
| D4 | The boxes turn the group like the fader. Alt for one channel only. |
| D5 | A track disarmed during a run is still followed until playing stops: the next take opens with what is really held. |
| D6 | The base is the session when the turning began; half a second without a change ends it. |
| F70 | "Timestretch" in the inspector of audio tracks: Sound (as before), Drums, Solo, Tape. For the whole track; events keep no mode of their own here. |
| F71 | "Groove from the selected events" in the Event menu and the Groove button of the toolbar: attacks of audio, starts of notes, up to 8 bars, on a 1/16 grid or the finer or 1/8 one that is set. Quantize follows it in the arranger and in the note editor, until "Off". Timing only, no velocities; the pattern is counted from the start of the song. |
| F72 | "Audio tracks are silent while their input is monitored" in the options, off by default. |
| U70 | A button after the time signature: the key at the position; a click changes that one, or sets one for the song. Changes further on are added on the Key track. |
| U71 | The strip has the number of its track. No option to hide it. |
| U72 | Alt+click on R and on the monitor button, in both places. A second one switches it off. |

Found on the way: the transport kept the window from being narrower than about 1450 points, more than many laptops have.
It now drops the processor and disk readout when there is no room for it.
