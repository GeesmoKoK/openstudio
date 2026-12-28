# Audit, round 25

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. `MANUAL/` is https://fenderstudiopromanual.fender.com/en/Content/.
Frozen copy `build/round25`, build `build-audit`; 70 of 70 ctest entries passed (without `rtmidi`).
"Run" means a probe of mine: `tests/probeA.cpp` and `probeT.cpp` (engine alone, offline; built with `tmp/build.sh`),
`probeU.cpp` and `probeW.cpp` (offscreen window and `ops::`, a copy of `arrange_test.cpp` run as its part `p25`; built
with `tmp/buildU.sh`). "Test" means the copy's own tests; "Code" means reading only. Line numbers are those of the copy.

## Part A. Round 24 fixes

| Item | Verdict | Evidence |
|---|---|---|
| D1 a channel that stops listening lets go | Partly | Code, Test. Run: a change of input channel can go unnoticed (D1) |
| D2 no seam with an event that goes on past the next | Partly | Test. Run: a seam behind a contained event is not found, plain X still writes fades on a container (D4) |
| D3 record offset keeps short notes | Met | Test, Code |
| D4 inspector Volume and Pan follow the group | Met | Test, Code (undo, selection change, inactive groups read only) |
| D5 disarmed during a run is still followed | Met for a track armed earlier in the run | Run. A monitored track armed for the first time does not get what is held (D6) |
| D6 grouped send keeps its distance | Met | Test, Code |
| F70 timestretch mode | Partly | Test. Run: event Pitch does nothing in Tape (D5) |
| F71 groove from events | Partly | Test. Run: a looped audio event gives timing for its first pass only (D3) |
| F72 tape-style monitoring | Met | Test, Code (export uses its own engine with the option off) |
| U70 key button | Met, with a regression | Run: the window no longer fits 1280 (D2) |
| U71 track numbers in strips | Met | Test, Code |
| U72 Alt+click on R and monitor | Met | Test, Code |

### Defects, worst first

**D1. Changing a track's MIDI input channel while a key is down leaves the note sounding.**
Run (`probeA`, organ, "All MIDI inputs"): channel 2 to 3, key held and then released: the level is the same 2 s after
the release. Also "All" to 1 (key on channel 5) and 4 to 5. 1 to 2 works. Stop or disarming ends it.
The tag of the input being listened to is `(device * 31 + channel) | 1` (`engine/core/process.cpp:503`), so the channels
0 and 1, 2 and 3, 4 and 5 and so on share a tag, no change is seen (`:504`), and the release is then filtered out as
another channel. By reading the same for the pedal, and for one device's channels.
Acceptance: every change of port or channel lets go of held keys and pedal (no `| 1` that eats the channel's low bit).

**D2. The window cannot be made 1280 points wide: the new Key button pushed the transport past it.** (from U70)
Run (`probeW`, offscreen, Fusion, default font): asked for 1280, the window stays 1295; minimum size 1295, all of it the
transport with the engine readout already hidden. With the Key button hidden the minimum is 1248. Panels and a 12 pt
application font do not change it; a real desktop font may. Round 24 had just fixed the transport for narrow screens.
`src/ui/shell/bars.cpp` (`createTransport`, the `tone` button).
Acceptance: the window is no wider than 1280 at its narrowest, the Key button included (drop or shrink something else).

**D3. A groove taken from a looped audio event has timing only in its first pass; the other bars are straight.**
Run (`probeU`): a one-bar beat with late hits, "Loop event content", stretched to 4 bars, "Groove from the selected
events": the groove is 4 bars long, offsets in quarter notes 0.04, -0.07, 0.12, 0.00 in bar 1 and 0 in every step of bars
2 to 4. Quantizing to it pulls bars 2 to 4 to the grid. `src/ui/arrange/state.cpp:336` reads each hit once with
`heardAt`; MIDI parts go through `heardNotes`, which follows the loop, and `state.cpp:421-428` already repeats hits.
Acceptance: every pass of a looped audio event gives its hits to the groove.

**D4. A short event inside a long one hides the long one's real seam from X.**
Run (`ops::crossfadeRange`): events a 0-6 s, b 2-3 s (inside a), c 5-9 s; range 10.5-11.5 quarter notes (5.25-5.75 s,
over the overlap of a and c): 0 seams. Only neighbours in start order are compared (`src/ui/arrange/ops.cpp:502-505`), so
a-b is refused and b-c does not touch. With events selected, `event.crossfade` then falls back to the plain crossfade,
and that has no containment rule at all (`ops.cpp:526-540`): run on a (0-6 s, 2 s fade-out) with b inside it, a's 2 s
fade-out becomes 10 ms and nothing is crossfaded.
Acceptance: each event is paired with the earlier one that reaches furthest into it; an event wholly inside another
changes neither fade, with the message.

**D5. The event's "Pitch" does nothing in Tape mode, and nothing on a reversed event in any mode.**
Run (`probeT`, 220 Hz file, Pitch +12): Sound and Solo give 440 Hz, Tape 220 Hz; reversed, all three give 220 Hz. The
inspector accepts the value and says nothing. The varispeed stretcher ignores its pitch argument
(`engine/core/disk.cpp:18`); reversed events never take the stretch path (`disk.cpp:110`, older than round 24). The
reference ties Transpose and Tune to speed in Tape mode (MANUAL/Editing_Topics/Timestretching.htm).
Acceptance: the pitch is heard (in Tape by the playback rate), or the field is disabled where it cannot work.

**D6. A monitored track armed with a key or pedal already down records neither.** (low)
Run: Monitor on, not armed, recording running; pedal down and a key held (heard), then R; another note; release all.
The take holds only the other note, no held key and no pedal down. Messages are kept only for tracks armed at some point
in the run (`engine/core/process.cpp:501-502`). The same track armed once before gets both.
Acceptance: a track that is monitoring is followed too, so that the take opens with what is heard.

## Part B. New differences

The manual pages were opened with WebFetch, which returns a condensed text. None of the six is under Missing, Untested or
out of scope in PARITY.md, and none was found under "New differences" of rounds 1 to 24.

### Functional

#### F73. All automation of a track cannot be removed at once
**Reference.** MANUAL/Automation_Topics/Editing_Automation_Envelopes.htm: a right-click on a track in the arrangement has
"Remove Track Automation", which clears all of the track's automation data.
**OpenStudio.** Code: a lane has "Clear lane" and "Delete lane" (`src/ui/arrange/tracklist.cpp:533-534`), one at a time and
only once it is shown. The track's context menu (`tracklist.cpp`, `contextMenuEvent`), the console's automation menu
(`src/ui/mixer/mixer.cpp:1244-1252`) and the command list have nothing for all of them (searched "remove automation",
"delete automation", "clear automation"). Not run.
**Impact.** Starting a mix pass again means showing and clearing each lane of each track.
**Acceptance.** A command in the track menu that empties every lane of the selected tracks, one undo step.

#### F74. The program cannot be told to open the last session when it starts
**Reference.** MANUAL/Setup_Topics/General_Options.htm: "When Studio Pro starts" offers doing nothing, opening the last
session, opening a default one, or creating a new one.
**OpenStudio.** Code: a start with no file shows the start page or an empty window; the only switch is "Show the start page
when the program opens" (`src/main.cpp:36-37`, `src/ui/shell/dialogs.cpp:569`). Searched "open last", "reopen",
"lastSession". Not run.
**Impact.** Going back to the work of yesterday, the most common start, takes a click through the start page every time.
**Acceptance.** A choice in the options: start page, last session, nothing. A missing file falls back to the start page.

#### F75. Arranger sections cannot be made from the markers
**Reference.** MANUAL/Mixing_Topics/Using_the_Marker_Track.htm: a right-click on a marker has "Create Arranger Sections
from Markers".
**OpenStudio.** Code: sections are made by hand or "Section from selection"; the marker menu has stop, go to and list
(`src/ui/arrange/globals.cpp:398-408`). Searched "from markers". Not run.
**Impact.** A song marked while tracking (Y at each part) has to be drawn a second time to be rearranged by sections.
**Acceptance.** An item in the marker menu: one section from each marker to the next (the last to the end of the material),
with the marker's name, one undo step.

### UI

#### U73. No metronome switch or level on the Main strip
**Reference.** MANUAL/Mixing_Topics/The_Console.htm: the Main output channel includes a metronome on/off and level control.
**OpenStudio.** Code: the Main strip has no such control (searched "metronome" and "click" in `src/ui/mixer/mixer.cpp`:
nothing); the level is in the metronome settings dialog, the switch in the transport. Not run.
**Impact.** Turning the click up or down for a player, a constant request while tracking, needs a dialog.
**Acceptance.** An on/off button and a level on the Main strip, the same values as the transport and the dialog.

#### U74. No fine pan control on a double-click of the console panner
**Reference.** MANUAL/Mixing_Topics/The_Console.htm: a double-click on a panner opens a larger one for fine adjustment.
**OpenStudio.** Code: a double-click recentres (`src/ui/mixer/controls.cpp:179`); the strip's text field takes dB only, so in
the console a pan value cannot be typed or set finely in a large control. The inspector's "Pan" box can. Not run.
**Impact.** Exact or small pan moves while mixing need the inspector. Recentring on double-click would have to move to a
modifier click, which is a choice for the owner.
**Acceptance.** A larger panner with a number field, opened from the strip's panner.

#### U75. No rack of the loaded instruments in the console
**Reference.** MANUAL/Mixing_Topics/The_Console.htm: the console has an Instrument Rack that lists the loaded instruments,
each with edit, rename, bypass, enable and remove, and a command to remove the unused ones.
**OpenStudio.** Code: an instrument is reached only from its own track or strip; the Performance window lists load per
plug-in, not this. Searched "instrument rack", "remove unused" (only unused media). Not run.
**Impact.** In a session with many instruments, finding one, or the ones nothing plays, means going channel by channel.
**Acceptance.** A list in the console: instrument, its track, open, bypass; a mark on those whose track has no parts.

## Part C. PARITY.md

| Line | Problem |
|---|---|
| Arrange: "quantizing to the groove of another event" | A looped audio event gives its first pass only (D3) |
| Arrange: "a timestretch mode for each audio track" | Event pitch is silent in Tape (D5) |
| Arrange: "stretched and pitched audio heard where it is drawn" | Pitch is not applied to reversed events (D5) |
| Recording: "takes ... keys held" | A monitored track armed late loses them (D6) |
| Missing | Add: removing all automation of a track, open last session at start, sections from markers, metronome on the Main strip, fine panner, instrument rack, until built |

## Not checked
- Real audio and MIDI devices, VST3 plug-ins, a visible window, other languages (the width was measured with one font
  family only).
- Live input: unplugged device, count-in, seek, pause and panic with keys held, a part playing the same key: read only or
  not at all. The long-session trim of the recording ring: read only.
- Record offset with several notes of one pitch moved to the take start (by reading they end up stacked), loops, positive
  offsets.
- Timestretch: `.song` files, bend markers, looped events, freeze and export in each mode.
- Groove: other meters, triplet grids, trimmed parts, saving and reopening, quantize ends: read only or not at all.
- Alt+click on folders, disabled tracks and groups: code and the copy's tests only.

## Outcome (2026-12-28)

The six defects and the six differences were checked in the code and all held; the manual pages were not opened a second
time. All are done and tested (`testRound25` in `tests/arrange_test.cpp`, run as `arrange_test round25`) without a sound
card or MIDI devices. The tests of the six defects were also seen to fail without their fix.

| Item | What was done |
|---|---|
| D1 | Every change of port or channel is noticed, and what is held is let go. |
| D2 | On narrow windows the output meter of the transport gives way, and after the engine readout the two boxes with the ends of the loop go too. The first two versions of this fix still needed 1314 with the wider font of Windows, as the tests there showed. The toolbar now also drops the drawing shape and the names of its boxes, and the test tries a much wider font. |
| D3 | Every pass of a looped event counts, for the groove and for going from attack to attack (one shared function). |
| D4 | Both crossfades pair each event with the earlier one that reaches furthest; one inside another is left alone. |
| D5 | Reversed events are pitched and stretched like the others, "Keep pitch" included. In Tape mode the pitch is that of the speed, so there the Pitch box is disabled and says why. |
| D6 | A track that is monitored is followed too. |
| F73 | "Remove all automation" in the track menus, for the selected tracks. The lanes stay, empty. |
| F74 | "When the program opens" in the options: start page, last session, empty session. A last session that is gone or does not open leads to the start page. No default session to open. |
| F75 | "Sections from the markers" in the menu of a marker and in the Transport menu. Sections that exist stay, and no new one is laid over them. |
| U73 | "Click" and a level on the Main strip. The level moves beat and accent together. A narrow Main has the switch only. |
| U74 | A double click on the panner (or Return) opens a larger one with numbers. Centring has moved to Ctrl+click. |
| U75 | A menu, not a panel: each instrument with its track, open, bypass, rename, remove, select its channel; "Remove unused" for those whose track has no parts, takes no notes from another and is neither armed nor monitored. |

Found on the way: the tools of the console pushed Main out of sight in narrower windows. Those with an icon now drop
their text there.
