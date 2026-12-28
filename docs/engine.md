# The engine (engine/core, engine/dsp, engine/include, engine/tests)

C++20 audio engine, called Sonora inside the code: it was written first for an Android program of the same author, and some
notes below still speak of that one (Kotlin, JNI, USB, Oboe). That part is not in this repository.
Processors register themselves, so the libraries are linked whole.

## Contracts (include/sonora)
- `processor.h` / `processor_registry.h`: `Processor`, `SONORA_REGISTER(id, Class, category, name, isInstrument)`.
- `timestretch.h`: `TimeStretcher` pull model (`inputRequired`/`process`), `SONORA_REGISTER_STRETCHER`. Core fallback = varispeed.
- `audio_driver.h`: `IAudioDriver`, `IMidiDriver`, `SONORA_REGISTER_DRIVER` / `_MIDI_DRIVER`. Core ships `null` and `file` drivers.
- `engine_api.h`: `sonora::Engine` (mirror of Kotlin `EngineController`).

## Threads
- control (JNI caller): keeps the model JSON, applies commands, builds an immutable `Graph` (topo-sorted nodes, PDC, buffers,
  clip/MIDI/automation schedules) and publishes it via an atomic pointer; the audio thread retires old graphs through an SPSC ring.
- audio (driver callback, `Engine::processBlock`): no locks/allocations (verified by the `rtsafety` test's operator-new hook).
  Transport commands and MIDI input arrive via `MpscRing` (see below); params via atomics; events leave via SPSC rings.
- disk: renders each track's clips in transport order (incl. loop wraps) into a per-track ring (2^17 frames); the audio thread
  reads it (fractional for varispeed). Locate = new generation; transport waits until rings are primed (max 0.5 s).
- record: drains capture rings to WAV/FLAC take files; emits RecordStarted/RecordStopped/MidiRecorded.
- offline mode (`setOfflineMode(true)`, used by render): disk rendering is done synchronously inside `processBlock`.

## Model mapping (SonoraJson schema, missing fields = defaults)
Gains linear, pan -1..1, clip positions per `timeBase`, MIDI in QN. Track kinds AUDIO/MIDI/INSTRUMENT -> source tracks,
BUS/GROUP/FOLDER/AUX -> buses, VCA -> gain/mute masters for `vcaIds`, MASTER/MONITOR. Output PARENT/MASTER/TRACK/HARDWARE/NONE,
sends PRE_FX/PRE_FADER/POST_FADER (+sidechain, MIDI, hwOut), FX positions INPUT/PRE_FADER/POST_FADER with bypass/wet/params/stateBase64,
`plugin.sidechainSource`. Clips: active take, startOffset, playRate (+preservePitch/pitchSemis -> TimeStretcher), reverse, loopSource,
channelMode, take gain/pan/phase, fades (shape LINEAR/FAST/SLOW/SMOOTH/SHARP/EQUAL_POWER, `auto` = crossfade with overlap),
`clip:gain` envelope, comping lanes (muted/solo). Automation lanes: volume pan panR width trim mute send:<id>:level|pan|mute
fx:<id>:<param|bypass|wet>, modes OFF/READ/WRITE/TOUCH/LATCH/TRIM (touch/latch/write record any target, also without a lane: send op `touch` while the control is held).
First-class model fields (read first, legacy `extra` location as fallback): `project.panLaw`, `project.root`, `project.recording{dir,format,bits}`
(dir relative to root, default `<root>/Media`; setRecordDir overrides until the next load), `transport.{preRecordSeconds,clickSample,clickAccentSample,clickCountInOnly}`,
`track.{midiTranspose,midiVelocity,midiRemapChannel,mpe}` (`midiVelocity`: percent, -100 to 100). Legacy extras: `project.extra.panLaw` (CONST_POWER_3DB|LINEAR_6DB|COMPROMISE_4_5DB|BALANCE_0DB), `project.extra.root`,
`track.extra.{midiTranspose,midiRemapChannel,mpe}`, `track.extra.stretchAlgo` (for takes without their own), `track.extra.midiOut{port,channel}`, `transport.extra.{preRecordSeconds,clickSample,clickAccentSample}`.

`track.extra.midiOut` sends to a MIDI port what the instrument of the track is given (without an instrument, what its note effects made), on `channel` 1-16
or as played (0). Messages carry the time they are heard at (output latency and the delay of the plug-ins
included); the disk thread, or `setMidiClock`, sends them once due, a few milliseconds late at most. Those of one audio block are sorted by time, and blocks keep
their order even when a driver asks for several at once. Nothing is sent while rendering. A track that is silenced (its switch or mute lane, a VCA, a folder or bus it
plays through, solo of others unless they are dimmed) sends no new notes. When it falls silent, changes port or channel or goes away, its own keys and pedals are let go and no others.
When the engine stops, sustain off and "all notes off" go to every channel of the ports in use, after all that was still waiting. At most 32 ports.

`fx.slots[].samples` = `{"<n>": {"mediaId"}}`: the files of a sampler (`"0"`: WAV, SFZ or SF2) or of the pads of the drum machine (`"0"`..`"15"`: WAV), by
their id in the pool. They are read when the project is loaded; one that cannot be read is reported once as `soundMissing` and tried again at the next load.

## Commands (`command(json)` -> `{"ok":true}` | `{"ok":false,"error"}`)
EngineCommands ops: addTrack removeTrack updateTrack (also "master") setParam addClip removeClip moveClip updateClip
setAutomationPoint removeAutomationPoint setTempoMap setPlugin. Extra: removePlugin, patch{patch: JSON merge-patch on project},
play pause stop record{armed} seek{seconds|qn} setLoop setPunch setMetronome{enabled,countInBars} setRecordOffset{frames,midiMs} setTapeMonitor{enabled} varispeed{speed} shuttle{speed}
touch{trackId,target,touching} sendMidi measureLatency setProjectRoot{dir} setRecordDir{dir,format,bits} setPanLaw{law}
midiLearn{path} midiLearnCancel midiMap/midiUnmap{channel,cc|nrpn,param,path} setMidiClock{enabled,mtc,fps,port}
midiPorts (-> `{ports:[{id,name,input}]}`; opens inputs plugged in since the start)
testTone{enabled} (1 kHz -18 dBFS on hw out 1+2, independent of the transport) inputLevels (-> `{peaks:[linear per hw input ch, max since the last call]}`)
monitorMono{on} (the main output is heard summed; renders are not affected)
setMeterTap{preFader} (all meters read before fader, pan and mute; also the loudness values)
preview{path,gain,loop,bpm,fileBpm} (empty path stops; with both tempos it plays at `bpm`, and a loop of whole beats in step with the song; decodes and stretches in the caller's thread) previewGain{gain} previewSeek{at:0..1} (position in `state.preview`, -1 when silent)
fxLoad{enabled} (-> `{loads:{effect id: share of the block time}}`, measured only while enabled)
setStopAt{seconds,enabled} (auto-stop at a position, unless it is inside an active loop; block accurate; ignored if playback started <50 ms before it)
render{request} (relative outputPath -> project root, parent dirs created) freeze{trackId,outputPath,startSeconds,endSeconds} importAudio{src,dst} peaks{audio,peaks} listProcessors{params?} (params:true adds each processor's ParamInfo).
`project.extra.mixer.dimSolo` with `dimSoloDb` (-12): what is not soloed is turned down instead of muted, once per path; renders ignore it.
Solo on a VCA solos its members. Tracks with `extra.cue` and the sends to them are left out of solo.
`setChase{enabled}`: notes that began before the position sound on play, seek and loop wrap (on by default).
`setMidiClock` during play: enabling sends position, "continue" and clocks; disabling sends stop; another port: stop to the old one, position and "continue" to the new.
The sustain pedal (CC 64) is lifted by stop, pause, seek and the end of a part, unless the part after it goes on with it; one held by a player goes down again. Parts that overlap and the player each hold it on their own: it goes up when nobody does. A track that stops listening lets go of the pedal and keys of its player.
An envelope with `bypass` is kept and not applied.
Controllers above zero when a MIDI take opens are written at its start (`events`, position 0), as are bend and what is held when a loop pass begins; a pedal still down at its end is released there.
`MidiRecorded` has `countIn` (notes played and released in the count-in, before 0) and, on a note held into the take, `early` (qn before its start).
Param paths: `<trackId>/<target>` with targets above plus solo soloSafe recArm phaseInvert.

## pollEvents()
`{"transport":TransportState,"state":EngineState(+latencySamples),"meters":{id:{peak[],rms[],truePeak[],clip,lufsMomentary,lufsShort,lufsIntegrated}},
"lufsIntegrated","timeNanos","events":[{type:XRun|RecordStarted|RecordStopped|MidiActivity|LatencyMeasured|RenderProgress|EngineError|
ProjectLoaded|AutomationWrite|MidiRecorded|MidiLearned|Frozen,...}]}`.

## Render
`render({settings: RenderSettings, startSeconds, endSeconds, outputPath, trackIds})`: private offline Engine, master and/or stems
(post-fader, PDC-aligned), tail, normalize (LUFS target + peak ceiling), mono/stereo, windowed-sinc SRC, TPDF dither (+noise shaping
via settings.extra.noiseShaping), WAV 16/24/32f or FLAC 16/24 (own encoder). Faster than real time unless `realtime`. `bypassMasterFx`: without the inserts of Main.

## Tests (ctest core_*, dsp_*)
tempo, resampler (SNR >90 dB), meter (EBU -23 LUFS, true peak), flac (bit-exact), mixing (pan laws, solo/solo-safe/implicit solo,
sends, VCA, FX wet/bypass), pdc (impulse alignment), fades (fades, reverse, offset, varispeed clip, equal-power crossfade),
automation (sample-accurate, trim, touch write), transport (loop wrap, locate, varispeed, stop-return, metronome accents),
midi (sample-accurate note), record (punch take, gap-free), export (float bit-exact, FLAC 24 bit-exact, stems+normalize+SRC, PDC),
rtsafety (no allocation in process() with clips, FX, sends, automation, metronome, recording, graph swaps), commands.

## Known limits
OGG/MP3/OPUS/AIFF export not built (no encoder). AAC/OPUS decode only on Android (MediaCodec, untested on device). Plugin params
are automated at block rate; bypassed latent plugins are not delay-compensated; dry path of wet/dry not latency aligned. Graph
rebuild resets PDC delay lines (possible click on structural edits). Meters are 2-channel. Negative shuttle (reverse disk rendering) is
untested; MIDI clips do not play in reverse. MIDI out to devices is sent from the disk thread (~2 ms jitter). midi:cc lanes,
tempo automation lane, LFO/modulators, param links, sysex playback: not implemented.

## Review-fix contracts (C++ review, 2026-11-17/18)
- **MpscRing** (`core/rt.h`): `cmds` (transport) and `midiIn` have several producers (UI/JNI/Ktor/MIDI threads, never the audio
  thread). Producers serialise on a spinlock around an SPSC ring; the audio thread pops lock-free. A full ring drops the command
  (push returns false); nothing blocks the audio thread.
- **drvMx** (`engine_impl.h`) guards driver/adapter/midiDrv/midiClockPort/inDev/outDev/lastError/drvName/lastCfg/startTried.
  Lock order **drvMx -> ctlMx** (`start()` calls `prepare()`). Disk/record threads are joined while drvMx may be held, so they
  only ever `try_lock` it. `pollJson` reads driver state under drvMx; `setMidiClock` takes drvMx (not ctlMx).
- **NaN guard**: `rt::sanitize` zeroes NaN/Inf after every node's processing (a plugin cannot poison the mix) and on every
  hardware output before it reaches the driver.

## Startup / driver selection
- `start(cfg)` without `"driver"`: owner of `inputDeviceId`/`outputDeviceId` among the registered drivers, else **`oboe`**, else
  any other real driver, else `null`. **`usb` is only chosen with `preferDirectUsb` or a `usb:` device id** (registration
  follows link order null, file, usb, oboe: the old "first real driver" rule picked `usb` and failed with
  `USB device not attached`). `state.driver` / `state.directUsb` report the choice.
- `lastError` is cleared by every `start()`; failures set `state.error` = `<driver>: <reason>` and post EngineError
  (`driver`/`open`/`start`). A driver warning after a successful start (Oboe: input could not be opened) stays in `state.error`
  with `running=true`.
- Transport without a stream: once `start()` has been used, `play`/`record(true)` retry the last start config when the
  stream is not running (a seek is only queued, applied when the stream restarts); if that fails, play/record are **not queued** and EngineError `noStream` + `state.error`
  `"play: audio stream not running (...)"` are reported. Host-driven engines (never `start()`ed: tests, render) are unchanged.
- Disk/record threads run whenever the engine is prepared: `startThreads()` is idempotent and is called by `prepare`,
  `rebuild` (when it prepares) and every `loadProjectJson`, so a restart after a failed first start (or `setRouting` before
  the first load) recovers. Tests: `core_drivers` (order, explicit usb, no-stream error + auto-restart, restart after a failed
  start, rebuild-before-load disk thread, input levels + test tone).

## Channels as inputs, sends that follow the pan
`input: {kind: "TRACK", sourceTrackId}`: the track monitors and records that channel after its fader. Its takes come with
`latencyCompensationFrames` = the latency of the source, plus the round trip of the device when a monitored input is heard in it. `sends[].followPan`: the send is panned like its channel at any tap
point and its own `pan` is not used, unless `pan` of the send is automated.
