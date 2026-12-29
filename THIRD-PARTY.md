# Third-party software

| Component | Licence | Use |
|---|---|---|
| [Qt 6](https://www.qt.io) | LGPL-3.0 | Program framework, shipped as separate shared libraries that you may replace. Source: https://download.qt.io |
| [VST 3 SDK](https://github.com/steinbergmedia/vst3sdk) 3.8.1 | MIT (`third_party/vst3sdk/LICENSE.txt`) | Hosting of plug-ins |
| [RtAudio](https://github.com/thestk/rtaudio) 6.0.1 | MIT (`third_party/RtAudio/LICENSE`) | Audio devices |
| [ASIO SDK](https://github.com/audiosdk/asio) 2.3.4 | GPL-3.0, Steinberg Media Technologies GmbH | ASIO sound cards on Windows; fetched while building |
| [ReaSet](https://github.com/Nathan-K-JS/ReaSet-JamRoom) (commit c0a1fea), by djenttleman | GPL-3.0 (`src/live/web/LICENSE`) | The web page for playing live, changed to talk to OpenStudio |
| [Sortable](https://github.com/SortableJS/Sortable) | MIT | Dragging in that page |
| [RtMidi](https://github.com/thestk/rtmidi) | MIT (`third_party/RtMidi/LICENSE`) | MIDI devices |
| [JSON for Modern C++](https://github.com/nlohmann/json) 3.11.3 | MIT (`third_party/json/LICENSE.MIT`) | Sessions |
| [dr_libs](https://github.com/mackron/dr_libs), [stb_vorbis](https://github.com/nothings/stb) | Public domain or MIT-0 / MIT | Reading WAV, FLAC, MP3 and Ogg Vorbis (`engine/core/third_party`) |
| [whisper.cpp](https://github.com/ggml-org/whisper.cpp) 1.9.6, with ggml | MIT, Copyright (c) 2023-2026 The ggml authors | Reading guide tracks; fetched while building. The [Whisper](https://github.com/openai/whisper) *small* model (MIT, Copyright (c) 2022 OpenAI) is downloaded only on request |
| [HTDemucs](https://github.com/facebookresearch/demucs) | MIT, Copyright (c) Meta Platforms, Inc. and affiliates | Separating finished songs. The code here is our own; the [weights](https://huggingface.co/cstr/htdemucs-GGUF) are downloaded only on request |
| [Beat This!](https://github.com/CPJKU/beat_this) | MIT, Copyright (c) 2024 Institute of Computational Perception, JKU Linz, Austria | Following the beat. The code here is our own; the [weights](https://huggingface.co/cstr/beat-this-GGUF) are downloaded only on request |
| [CrispASR](https://github.com/CrispStrobe/CrispASR) | MIT | Read to learn how both networks are computed with ggml; the two files of weights come from its author |
| [zlib](https://zlib.net) | zlib | Compressed session files |
| [OpenSSL](https://www.openssl.org), libxcb, libxkbcommon | Apache-2.0, MIT | Libraries that Qt needs (Linux packages) |
| `ccprobe.song` ([studio-one-mcp](https://github.com/NeanderthalMan/studio-one-mcp)), `canon.dawproject` ([dawproject](https://github.com/bkbkb-net/dawproject)) | MIT; Apache-2.0 or MIT | Test files (`tests/data/SOURCES.md`) |

VST is a registered trademark and ASIO a trademark of Steinberg Media Technologies GmbH.

## Session and exchange formats

`src/format/song_reader.cpp`, `song_writer.cpp` and `common.cpp` are our own code. The layout of `.song` files is not
published; it was learned from the files themselves and from these projects, from which constants, tables and element
names were taken (all MIT licence):

- songlib, https://github.com/tphzz/songlib, Copyright (c) 2026 tphzz
- studio-one-file, https://github.com/halkawasemi/studio-one-file, Copyright (c) 2026 halkawasemi
- studio-one-mcp, https://github.com/NeanderthalMan/studio-one-mcp, Copyright (c) 2026 Adam Morgan

DAWproject is an open format by Bitwig, https://github.com/bitwig/dawproject (MIT licence).

MIT licence text: Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
associated documentation files (the "Software"), to deal in the Software without restriction, including without
limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software,
and to permit persons to whom the Software is furnished to do so, subject to the following conditions: The above
copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

