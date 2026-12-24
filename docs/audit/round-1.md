# Audit, round 1

Reference: Studio One Pro 7 / Fender Studio Pro 8.x. Line numbers are those of the tree on 2026-12-22.
Manual pages are under https://fenderstudiopromanual.fender.com/en/Content/ (abbreviated `MANUAL/`).

## F1. Hardware controllers cannot be linked to parameters

**Reference.** A knob or fader on a MIDI controller can be linked to a mixer or plug-in parameter: from the control's
right-click menu, from an assign button or shortcut, or by dragging onto a control map. Linked controls can then drive
automation. MANUAL/Control_Link_Topics/Control_Linking.htm, MANUAL/Control_Link_Topics/Automation_with_Hardware.htm

**OpenStudio.** The engine can learn and map CCs/NRPNs (`engine/core/engine.cpp:447-461`, `556-576`), but nothing in
`src/` ever sends `midiLearn` or `midiMap` (search for both names in `src/`: no hit), and the `MidiLearned` event is not
handled (`src/ui/arrange/state.cpp:429-437`). No menu, command or control offers it. The map lives only in engine memory
(`engine/core/engine_impl.h:204`), not in the session or settings.

**Impact.** Anyone with a controller has to mix and tweak instruments with the mouse.

**Acceptance.**
1. A volume fader, pan, send level and a plug-in parameter each offer "learn"; the next CC received becomes linked.
2. Sending that CC then moves the parameter, and the on-screen control follows.
3. The link can be removed, and survives closing and reopening the program.

## F2. Automation is only recorded for some track controls, and only into lanes that already exist

**Reference.** An automation mode covers the related parameters of the device, including plug-in parameters; in
Write/Touch/Latch, moving a control during playback records it (MANUAL/Automation_Topics/Automation_Modes.htm). A
parameter moved in Write mode is added to automation without preparing it first
(https://www.soundonsound.com/techniques/studio-one-automation-breathes-life-mixes).

**OpenStudio.**
- Only volume, pan, right pan, width, trim and mute have a write slot (`engine/core/build.cpp:535-540`); `touch`
  rejects any other target (`engine/core/engine.cpp:347-353`). Send level/pan/mute are always evaluated as not rolling
  (`engine/core/process.cpp:118-133`). Insert parameters are never written.
- Written values come only from lanes already in the graph (`engine/core/process.cpp:451-459`, built from the track's
  `automation` array). Choosing a mode (`src/ui/mixer/mixer.cpp:991-993`, `src/ui/shell/inspector.cpp`, "Automation")
  creates no lane, so riding the fader in Latch on a fresh track records nothing.
- Only the mixer sends `touch` (`src/ui/mixer/mixer.cpp:275-278`). The track-list fader
  (`src/ui/arrange/tracklist.cpp`, `Volume` drag) and the inspector do not, so in Touch/Latch they cannot write.

**Impact.** Vocal rides into a reverb send and filter or effect sweeps cannot be performed; volume rides silently
record nothing unless the lane was opened first.

**Acceptance.** On a new track with no automation, in Write, Latch and (while held) Touch, moving each of: volume from
the mixer, track list and inspector; a send level; an insert parameter, during playback, leaves a lane for that
parameter whose points follow the movement. Playing back in Read reproduces it.

## F3. Mixdown and stems can only be written as WAV or FLAC

**Reference.** Export offers, among others, MP3, Ogg Vorbis, M4A/AAC and AIFF, with bit-rate choices for the lossy
ones. MANUAL/Mixing_Topics/Mixing_Down.htm

**OpenStudio.** The format list is WAV and FLAC only (`src/ui/shell/dialogs.cpp`, `createExport`, the `format` combo),
for both "Export mix" and "Export stems". `FileFormat` names Mp3 and Ogg (`engine/core/audio_file.h:31`) but `createAudioWriter` refuses them
(`engine/core/audio_file.cpp:320-325`).

**Impact.** Sending a rough mix to a client or a phone needs a second program. An encoder is a new dependency, which
SPEC.md says to ask the lead about.

**Acceptance.** Export mix and Export stems can produce an MP3 at a chosen bit rate that standard players open, with the
same range, loudness and tail options as WAV.

## U1. Dragging an effect from the browser onto the mixer or inspector does nothing

**Reference.** An effect can be dropped on any console channel, on a particular insert position (on an occupied slot it
replaces), or on a send/empty console space to make a new FX channel.
MANUAL/The_Browser_Topics/Instruments_and_Effects_Tabs.htm

**OpenStudio.** Only the arrange canvas and track list accept drops (`src/ui/arrange/canvas.cpp:47`,
`src/ui/arrange/tracklist.cpp:39`). No mixer widget and not the inspector calls `setAcceptDrops`; the main window sets it
(`src/ui/shell/main_window.cpp:60`) but overrides no drag handler (`main_window.h`). Workarounds: double-click in the
browser (goes to the selected track) or the "+" menus.

**Impact.** The most common way of adding effects while mixing is dead; the cursor just refuses.

**Acceptance.** Dragging an effect from the browser onto a mixer strip appends it to that channel (FX, bus and master
included); onto a position in the insert list inserts it there; onto the inspector's insert list adds it to that track.
Each is one undo step.

## U2. Mixer and editor cannot be detached into their own windows

**Reference.** The console and the editor each have a detach button giving a resizable window that can go on a second
monitor, with all functions, and can be re-attached. MANUAL/Mixing_Topics/The_Console.htm,
MANUAL/Editing_Topics/Edit_View_Event_Editing.htm

**OpenStudio.** Both are tabs of one lower panel whose only panel control is close
(`src/ui/shell/main_window.cpp:82-118`); there is no detach command. Screenshot:
`openstudio tests/data/canon.dawproject --size 1480x900 --run view.mixer --screenshot mixer.png`. Mixer and editor also
cannot be seen at the same time.

**Impact.** Dual-screen users cannot keep the console up while arranging; on one screen, mixer, editor and timeline
compete for height.

**Acceptance.** Mixer and editor can each be moved to a separate, resizable top-level window and back; both can be open
at once with the arrangement; keyboard shortcuts keep working there; closing the window re-docks or hides the panel.

## U3. Dragging vertically in the timeline ruler does not zoom

**Reference.** Click-and-drag up or down in the Arrange or Editor timeline zooms horizontally.
MANUAL/Editing_Topics/Navigating_With_Zoom.htm

**OpenStudio.** A ruler press starts a seek, and the move handler only moves the cursor; vertical movement is ignored
(`src/ui/arrange/globals.cpp`, `GlobalLanes::mousePressEvent` `mode_ = Seek`, `mouseMoveEvent`
`if (mode_ == Seek) { s->setCursor(snap(q)); return; }`). In the note editor a ruler press only seeks
(`src/ui/editors/note_view.cpp`, `mousePressEvent`, `p.y() < kRuler`). Zoom needs Ctrl+wheel, E/W, the small buttons or
the overview strip edges.

**Impact.** The navigation gesture used dozens of times an hour does nothing.

**Acceptance.** Pressing in the arrange ruler and dragging vertically changes the horizontal zoom continuously, keeping
the time under the press point fixed; the same in the editor ruler. A click without movement still positions the cursor.
