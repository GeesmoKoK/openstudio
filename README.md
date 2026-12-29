<p align="center"><img src="packaging/icon.png" width="112" alt=""></p>
<h1 align="center">OpenStudio</h1>
<p align="center">Free, open-source digital audio workstation.<br>
Record, edit and mix audio and MIDI, with VST3 plug-ins. Linux first; Windows and macOS from the same code.</p>
<p align="center">
<a href="https://github.com/GeesmoKoK/openstudio/releases"><b>Releases</b></a> ·
<a href="#what-it-does">What it does</a> ·
<a href="#build-from-source">Build</a> ·
<a href="docs/PARITY.md">What is missing</a></p>

![The arrangement: tracks, events and browser](docs/images/arrange.png)

OpenStudio works in a similar way to Studio One, and reads and writes its `.song` sessions, with [limits](docs/PARITY.md#limits-of-song).

> **Early version.** It has a large automated test suite, but nobody has worked with it by hand on a real sound card yet,
> and no `.song` file written by it has been opened in the original program. Keep copies of your sessions.
> OpenStudio is an independent project, not made, approved or supported by PreSonus or Fender.

## What it does

- **Arrangement:** audio, instrument, folder, bus and effect tracks; fades, crossfades, ripple, layers and comping, freeze
- **Global tracks:** markers, arranger sections, chords, key, tempo and time signature
- **Editors:** notes, drums, patterns, score and audio
- **Mixer:** inserts, sends, sidechain, cue mixes, groups, VCA, scenes, automation
- **Sound:** built-in effects and instruments of its own, and VST3 plug-ins
- **Live:** [plays multitracks](docs/live.md): prepares each song from its separate tracks, or separates a finished song into drums, bass, voice and the rest; finds the tempo, also when it changes; makes a session from the songs of the day in any order and key, and jumps between songs and sections, also from a phone
- **Audio menu:** sound card, buffer and sample rate; ASIO and WASAPI on Windows, PipeWire, JACK, PulseAudio and ALSA on Linux
- **Languages:** English, Chinese, Hindi, Spanish, French, Arabic, Bengali, Portuguese and Catalan. It starts in the one of the system; Options ▸ General changes it
- **Files:** `.song`, DAWproject and MIDI; export to WAV and FLAC, and to MP3, AIFF, Ogg and M4A when `ffmpeg` is installed

[docs/PARITY.md](docs/PARITY.md) lists what is tested, untested and missing: a clip launcher, a mastering page, a show page and others.

![The mixer](docs/images/mixer.png)

## Install

Get the files from the [latest release](https://github.com/GeesmoKoK/openstudio/releases/latest). They include Qt.

| System | File | How |
|---|---|---|
| Windows 10 and 11 | `OpenStudio-…-x64-setup.exe` | Run it. It is not signed, so Windows shows a warning: More info ▸ Run anyway |
| macOS 13 or newer, Apple silicon (test version) | `OpenStudio-…-arm64.dmg` | Drag it to Applications. It is not signed by Apple: open it once, then System Settings ▸ Privacy & Security ▸ Open Anyway |
| Fedora | `OpenStudio-…-x86_64.rpm` | `sudo dnf install ./OpenStudio-*.rpm` |
| Other Linux (Ubuntu 22.04, Debian 12… or newer) | `OpenStudio-…-x86_64.AppImage` | Make it executable and run it. No installation |

No account, no analytics. The web page for playing live is off until you turn it on. The program connects to the internet only if you press Download, for the files that let it [separate songs, follow their beat and read guide tracks](docs/live.md#downloads).

## Build from source

You need CMake 3.28+, a C++20 compiler, Ninja, Qt 6 (6.10 is what we use) and zlib.

Fedora:

```sh
sudo dnf install cmake ninja-build gcc-c++ qt6-qtbase-devel zlib-devel alsa-lib-devel pulseaudio-libs-devel libxcb-devel
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/openstudio
```

Configuring fetches [whisper.cpp](https://github.com/ggml-org/whisper.cpp) (10 MB), used to read guide tracks, separate songs and follow their beat. `-DOPENSTUDIO_SPEECH=OFF` builds without it.

For Windows and macOS, [the build workflow](.github/workflows/build.yml) is the exact recipe.

Tests need no screen: `ctest --test-dir build --output-on-failure`

## How it is made

C++20 and Qt 6 Widgets. `engine` is the audio engine, `src` the program, `docs` the notes and the audits that compare it
with the reference. Most of the code was written with an AI assistant (Claude), directed by the author.

## Licence

[GPL-3.0-or-later](LICENSE). Third-party parts are in [THIRD-PARTY.md](THIRD-PARTY.md).
Studio One is a trademark of its owner, used here only to describe compatibility. Not related to the OpenStudio building energy software.
