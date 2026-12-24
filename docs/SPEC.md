# OPENSTUDIO - native desktop DAW (Linux first; macOS and Windows from the same CMake tree)

Goal: the functional scope and workflow of Studio One Pro 7 / Fender Studio Pro 8.x, plus reading and writing its
`.song` sessions. Parity target = functions, commands, editing behaviour, panel arrangement, file interoperability.

## Identity (hard rule)
OpenStudio is its own product. Own name, icons (drawn by us in QPainter), palette (`ui/theme.h`), effect and
instrument names, presets, sounds and texts. Never copy or trace PreSonus/Fender logos, skins, icons, plug-in faces,
presets, samples, manual text or product names. Third-party names appear only when describing compatibility.
Never bypass licensing or decrypt protected content.

## Layout
engine/        C++17 engine from Sonora: graph, PDC, automation, recording, render, built-in processors
src/core/      Doc (JSON project + undo), EngineBridge, Commands registry.
src/format/    .song reader/writer, UBJSON .musicx, MIDI file, DAWproject
src/audio/     RtAudio/RtMidi drivers, VST3 processor adapter, plugin scan
src/plughost/  VST3 hosting class (from Proscenium)
src/ui/shell/  main window, transport, browser, inspector, start page, dialogs, menus
src/ui/arrange/ ruler, global tracks, track list, timeline, tools, automation lanes, launcher
src/ui/mixer/  console, channel overview, sends/inserts, generic plug-in editor
src/ui/editors/ note, drum, pattern, score, audio editors
tests/         one self-checking executable per module, run by ctest

## Stack
C++20, Qt 6 Widgets with custom QPainter views, nlohmann/json, zlib.
No POSIX-only calls outside `#ifdef`. Paths via std::filesystem / QDir.

## Data model
The project is the Sonora JSON schema (docs/model.md): gains linear, pan -1..1, colours ARGB int, MIDI in quarter notes,
clip position/length in `timeBase` (TIME seconds | BEATS quarter notes). Anything without a field goes to `extra`.
Foreign data from a .song that we do not understand is preserved for the round trip, never dropped silently:
the importer returns a list of warnings that the UI shows.

## Functional checklist (docs/PARITY.md tracks state: verified / untested / missing)
Arrange: audio+instrument+automation+folder tracks, buses, FX and VCA channels; arrow/range/split/erase/paint/mute/bend/
  listen tools; snap modes; slip, ripple, stretch; fades, crossfades, event gain and pitch envelopes; layers and comping;
  groups; bounce, freeze, transform; scratch pads; track versions; overview strip.
Global: markers (several tracks), arranger, chord, key, tempo, signature, lyrics.
Editors: note, drum, pattern, score, audio (bend markers, transient detect, quantize, groove).
Mixer: narrow/wide, inserts, sends, cue mixes, sidechain, groups, scenes, channel overview, dim solo.
Automation: off/read/touch/latch/write/trim; track lanes and event envelopes.
Launcher: clips, scenes, quantized launch. Mastering page: sequence, loudness, export. Show page: setlist, patches.
Browser: instruments, effects, loops, files, pool, search, preview. Macros, key-command editor, customisation.
Services that need the vendor's cloud or licensed third-party engines are out of scope and listed as such in PARITY.md.
