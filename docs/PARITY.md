# Parity with the reference (Studio One Pro 7 / Fender Studio Pro 8.x)

State on 2026-12-27.

- **Tested**: an automatic test exercises the behaviour in this program. It does not mean the result was compared with
  the reference program: we have no copy of it, so the comparison is always against its public manual and release notes.
- **Untested**: written, but no test covers it, or something essential has not been tried.
- **Missing**: does not exist. Nothing in the program pretends otherwise.

## Tested
| Area | What |
|---|---|
| Arrange | loop ends set at the cursor and the loop shifted by its length, following the playhead by the page, in the middle or at the left, long notes that sound when playback starts in them, a crossfade as long as a range over the seam, zoom to the loop, a timestretch mode for each audio track, quantizing to the groove of another event or audio part, with strength, swing, range and note ends shared with the note editor, zooming to a box drawn with Alt+Shift, a double click of the range tool splits, the automation mode of the selected tracks by command, a range that raises or lowers automation, points dragged along one axis (Ctrl) or finely (Shift), events that keep their time when dragged straight to another track, selecting the muted events, several tracks selected with Shift+Up and Down, a track for each input, events named with a double click or with their track (Shift+Enter), hiding the disabled tracks and sweeping over the boxes of the track list, the tool that Ctrl borrows marked on the toolbar and chosen there, sections from markers, removing all automation of a track, the key in the transport, files renamed, filed and put in the trash from the browser, a fader and meter in the inspector, a ruler and clock in bars, seconds, time code or samples, the instrument opened and changed from the track column, import, move, split, trim, fades with a curve handle, crossfades, gain, ripple, slip, layers and comping, one layer on its own (Shift+click also loops it), keeping the comp when a whole layer is used, other takes in place with Alt+wheel, disabling tracks, freeze with a choice of tail and with or without the original, bounce, undo; an edit of tempo or time that a frozen track cannot follow unfreezes it; things added while frozen stay after unfreezing, copies of the rendering too; freeze and bounce with a sidechain; duplicate and insert, also inside an event, with layers and automation; gain of one event of a selection with Alt; moved events snapping by their start or their end; a range from transient to transient; several automation points selected, moved and deleted together, or given a typed value; events saved as WAV or MIDI files; M4A and AAC imported through ffmpeg; automation following moved and duplicated events, with ripple and across tempo changes too (can be switched off); layers following their events, per track: a take that finds its place taken waits in an extra layer and goes only with its event; a closed folder edited as blocks (move, size, duplicate) and arming or monitoring all in a folder; pan in the track header; track list filter by name and "show only" commands; other audio under an event (Alt + drop, Ctrl + Alt for all that use the file); duplicating tracks with or without their events; second tool on Ctrl, arrow on Alt; arrow selecting ranges in the upper half of a track; adding several tracks at once; shared copies of instrument parts, kept when moved; sizing two adjacent events as one; new track by dragging an event below the last; hiding tracks; loops fitted to the tempo from a file tempo (typed, or read in the file name); strip silence, also of looped events; Tab to the next or previous transient; audio quantized by its transients (100 %, 50 %, restore), grouped events together; stretched and pitched audio heard where it is drawn (rendered and measured: every algorithm, 44.1 and 48 kHz files, bend markers, splits); audio parts (merge without rendering, move, trim, fade, crossfade, stretch, dissolve); transpose and velocity of one instrument part, also for what is recorded or stepped into it; merging parts with muted and looped ones; colour of one event; Ctrl + wheel for track heights |
| Global | chords taken from instrument parts, a bar line dragged to fit the tempo, a tempo track taken from a performance (per bar or per beat), markers with buttons in the transport, cut, copied and pasted, called up by number, stopping playback (not inside an active loop), and in a list; arranger sections (create, duplicate, delete, colour, and dragged with all that is in them, automation of Main included), tempo and signature track, loop with typed start and end, or following the selection, cursor going to the selected events and notes, cursor to the mouse pointer, ruler (drag down/up zooms) |
| Editors | drum hits painted by dragging, drum maps kept for other songs, a score with changes of key and metre and every pass of a looped part, saved as PDF, note and audio editing, a range marked in the audio editor (delete, split, mute, gain), cut, copy and paste of notes (also into looped parts), nudging notes by the grid or a bar, also in a trimmed part, typed start, end, length, pitch, velocity and mute of notes, height of the waveform drawing, default velocity of new notes, velocity dragged on the note, double-click to add and delete notes, gain envelope (with a bypass), bend markers, slicing at transients; step input from a MIDI keyboard with rest, back and step length |
| Mixer | sends that follow the pan of the channel, a send dragged onto another channel, or moved with its automation, K-20, K-14 and K-12 on Main, average and peak in one meter, peak hold, a clip counter on Main, inserts, sends, cue mixes, sidechain, groups in a list with their linked controls (also inserts, sends and editing), VCA (also under another VCA), scenes with a name, channel overview, drop effects from the browser or on the inspector; drag an insert to another strip, a track or the inspector to copy it, or to another strip with Shift to move it; all inserts or sends of a channel removed at once; copy and paste of channel settings; input and output for all selected channels; an effect dropped on the sends makes a return; list of what feeds a bus; solo keeps sidechain keys working unheard, chosen on the insert or sent; metering before the fader; main output heard in mono; clearing the solos and bringing them back, the others turned down instead of muted while one is soloed; all inserts off and back; preset library kept between sessions; settings copied from an insert to another of the same plug-in, or kept as its default; the other inserts of the channel at the top of the window of a built-in plug-in |
| Automation | off, read, touch, latch, write, trim; lanes appear when a control is ridden (track, send, insert parameter) |
| Hardware control | link a MIDI CC to volume, pan, mute, send level or a built-in effect parameter, stored in the session; buttons and keys of a controller that run commands, kept on the computer; MIDI clock and time code sent to a port, also round a loop and when switched, or sent to another port, during play; instrument tracks that play external instruments (port and channel), several on one port, muted and soloed like the others; velocity and transpose of an instrument track |
| Recording | input selector on the track and in the inspector (none while frozen), also with other channels as input; crossfades at the edges of a punched take; takes, punch, loop takes (with what is held as the loop goes round), recorded audio and notes moved by a set offset, tape-style monitoring, one track alone armed or monitored with Alt, the click on the Main strip, a larger panner, a list of the instruments in the console, opening the last session at start, the click rendered to a track, count-in with the beats left, keys held into the downbeat and, if wanted, all notes of the count-in, pre-roll in bars; metronome level and "only while recording", or only during the count-in; notes quantized while recording, per track; computer keyboard as a MIDI input; one MIDI port and channel as input of a track; a light for incoming MIDI in the transport; input level of armed tracks that are not monitored; return to start on stop as a switch; instrument and audio input following the selection |
| Panels | mixer and editor docked or in their own windows; listening to a file in the browser before adding it, at the tempo of the song when the tempo of the file is known, looped, with level and position; favourite, recent and hidden plug-ins; load of each insert and instrument, with a switch; the pool shows the file of the selected event; pool menu: rename, remove, delete a file, look for all missing files in a folder |
| Export | mix, and one file for each ticked track or channel, whole or from marker to marker, dry or as when soloed (sends, buses, master), whatever is soloed, as WAV, FLAC; AIFF, MP3, Ogg Vorbis, M4A when `ffmpeg` is installed |
| Files | recent sessions pinned to the top, key commands to a file and back or as text, a mix without the effects on Main, a bar with the macros, a search for commands, own `.tram`, own templates, named versions, tracks, tempo, markers and chords imported from another session (`.tram` or `.song`), crash recovery, MIDI files, DAWproject, `.song` reading and writing (see the limits below) |
| Plug-ins | VST3 on Linux: scan in a separate process, audio, parameters, state; own sounds in the sampler (WAV, SFZ, SF2) and on each pad of the drum machine |

## Untested
- Editing in the drum, pattern and score editors: the tests open them and create a pattern, nothing more.
- Default length of new notes set in the note fields; restoring the length of notes quantized at both ends;
  Ctrl + wheel and ruler wheel in the note editor.
- Stretching: attacks may sound up to 5 ms early (8 ms when slowed down or pitched down a lot, 14 ms with the WSOLA
  algorithm). Measured from 80 % to 125 % speed and from -5 to +2 semitones; far outside that it is worse: 17 to 28 ms at
  50 %, up to 70 ms at 25 % speed or two octaves down. The pitch effects used as inserts report a fixed latency that has not been measured at other pitches.
- Own metronome sounds; replacing a stored preset with one of the same name; detecting the tempo of a file; clicking
  away the clip mark of a track.
- Switching solo during playback on a track with a sidechain key (only offline renders).
- "Show in folder" in the pool; dragging an insert between two windows.
- Pre-roll recorded through a real sound card; MIDI links on switches and lists; vertical zoom on the audio editor ruler and
  from the loop strip of the arrange ruler;
  presets of VST3 plug-ins.
- The program in a visible window with a real sound card: all runs were offscreen or with silent output.
- `.song` files with audio, mixer and sends: only synthetic files. The one real file has a single MIDI track. No file
  written by us has been opened in the reference program.
- `.song` interpretation of pan direction and colour order, and of the velocity of a part: read as a share of the written
  velocity (0 leaves it alone, -0.5 halves it), which no real file has confirmed.
- `.song` files do not get the "stop here" of a marker, and it has not been checked what the reference does with it.
- Dragging events onto the browser in a real window.
- SF2 files in a sampler loaded from the window (the engine test plays one); which sounds of an .sfz are missing: that is not reported.
- The file dialogs for key commands and sounds.
- The question about missing files when a session is opened; copied and default settings of VST3 plug-ins.
- Fades of one event of a selection with Alt; stems without the effects on Main.
- Pan automation, and the dual and stereo pan modes, with a send before the fader that follows the channel.
- Cursor going to dragged notes and to a moved marker; disabling a track with VST3 plug-ins.
- MIDI linking, commands and inputs with a physical controller, clock and time code with a device that follows them, and an external instrument (tests inject and collect the messages);
  linking with VST3 parameters. A key that runs a command is also played by the armed tracks.
- The input menus of the console and the track column with MIDI ports; the file dialog and the paper size of the score.
- Moving a control inside a VST3 plug-in's own window: it is saved, but not recorded as automation.
- Large sessions: every edit reloads the whole project into the engine.
- macOS and Windows: the automatic tests run there, but nobody has used the program by hand.
- A session can name audio, samples included, on a network share, as studios with shared disks need; opening one from a stranger on Windows can
  therefore contact that server.

## Missing
Large pieces:
- Launcher (clips, scenes, quantized launch)
- Mastering page (sequence, loudness report, album export)
- Show page (setlist, patches, players)
- Scratch pads; track versions

Smaller pieces:
- Shared copies of audio parts; export between two chosen markers, session start and end markers, split mono files
- Opening an audio part in the editor, and reversing, looping or bending it as a whole: it has to be dissolved first
- Choosing which event of a group gives the transients (it is the first that has any); loop length instead of loop end in
  the transport; slicing with quantize and merge in one step
- File tempo from the data inside a loop (ACID chunk); looping an event by its corner; zoom toggle and zoom history; quintuplet and septuplet grids;
  tracks following chords; linking the track list to the console
- Dropping a sound on the track of a sampler, or loading EXS, Giga or Kontakt files; a line of drum hits over several rows
- FX chains and track presets; plug-ins sorted by vendor
- Pitch envelope on events; Event FX (effects on one event)
- MIDI controller automation lanes (`midi:cc`)
- Note effects (arpeggiator, repeater, chorder, input filter); retrospective recording
- Exploding the pitches of a part to tracks; a transpose for the whole session in the transport; pool: sorting, converting
  and copying in external files; dragging tracks with Ctrl to duplicate them
- Post-roll; locking a whole track; session information and notes on tracks and channels; sync points and snapping to
  zero crossings; splitting the notes that cross a split; assigning inputs or outputs to several channels in ascending
  order; nudging by milliseconds when snap is off
- Track list: icons to hide a kind of track, undo of its own for what is hidden, meters, layers and lanes in the list;
  automation following events that are cut and pasted; grouping and routing a folder from its own buttons
- Printing the score directly, or the scores of several tracks together; the input meter of an instrument track
- Tuner; moving or bending an automatic crossfade with the mouse
- Metronome: subdivisions, a click per output
- Macro bar: groups, pages, buttons for plain commands
- Plug-in parameter automation when reading a `.song`
- VST2, AU, CLAP and LV2 plug-ins; plug-ins with several outputs; MIDI device hot-plug; bank and program of an external instrument, a delay of its own, and its audio return on the same track
- Video track
- Tests of ASIO with a real sound card: it is included on Windows, and nobody has tried it on hardware yet
- New in 8.2: several marker tracks, per-note sound variations, MIDI 2.0

## Limits of `.song`
Saving compares the file with the session and warns about whatever was lost. Layers are stored, but only one per track can
sound. Not stored: the MIDI output of a track, takes of an event other than the active one, our own instruments and effects, track inputs, disabled tracks, soloed layers, bend markers and other settings the format has no
place for here, automation curves (straight lines), MIDI events other than controllers, bend and channel pressure. Audio parts are
written as the events in them. File tempo and tempo mode are kept in an entry of our own, which other programs ignore.
Reading: fades are linear, event normalisation and pitch-editor data stay in the file but are not applied.

## Out of scope
Vendor cloud services and licensed third-party technology: stem separation, Melodyne/ARA vocal tools, Dolby Atmos
renderer, the vendor's store, content and hardware remote apps. The reference's own effects, instruments, presets, sounds
and artwork are not reproduced: OpenStudio has its own.
