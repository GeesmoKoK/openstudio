# sonora_dsp (engine/dsp)

Static lib `sonora_dsp` (C++17, host + NDK arm64/armv7/x86_64). All plugins are `sonora::Processor`s registered with `SONORA_REGISTER`
(link whole-archive). Param ids are indices (`paramInfo(i).id == i`); order below is stable. `saveState` = `'SNR1'|n|floats|extraLen|extra`
(sampler stores the loaded file path, waveshaper its table). `saveState(nullptr,0)` returns the required size; with a too-small buffer it returns 0.

## Build / test
`cmake -S engine -B engine/build-host && cmake --build engine/build-host && ctest --test-dir engine/build-host` (or standalone: add_subdirectory(engine/dsp) with `SONORA_INCLUDE_DIR`).
Tests: `sonora_dsp_tests <group>`; `sonora_dsp_tests docs` regenerates the tables below.

## Extra interfaces (`include/sonora/dsp_api.h`, `dynamic_cast` from `Processor*`)
- `IRLoadable` (sonora.convolver, sonora.convreverb): `setIR(...)`, `loadIRFile(wav)` - thread-safe, IR rebuilt on a worker thread. Convolver latency 256 samples (reported).
- `SampleLoadable` (sonora.sampler: .wav/.sfz/.sf2): `loadFile`. `PadLoadable` (sonora.drums): `loadPadSample(pad, wav)`.
- `FeedSource` (`src/base.h`): `feedCount/feedName/readFeed` for analysis data (EQ spectrum+response, GR meters, spectrum, scope, gonio, phase, LUFS `momentary,short,integrated,LRA,TP,samplePeak`, tuner `Hz,note,cents,conf`, autotune).
- Offline: `loadWavFile`, `detectTransients`, `estimateTempo` (bpm + beat grid), `detectPitchYin`, `trackPitch` (YIN + Viterbi).
- Time stretch (`timestretch.h` registry): `sonora.phasevocoder` (transient reset + peak phase locking, optional formant preserve), `sonora.wsola` (mono/vocal), `sonora.granular` (percussive). Pitch independent of ratio. Latency = frame length (4096@48k PV, ~1536 WSOLA).
- Sidechain: comp, gate, ducker, filter, vocoder (external carrier) read the `sidechain` AudioBuf when "External SC"/"Carrier=External".
- Instruments overwrite the audio buffer; MIDI: note on/off, pitch bend, mod wheel (CC1), sustain (CC64), CC120/123 all-off.

## Notes
EQ dynamic bands: Dyn Mode 1 = apply band gain when above threshold, 2 = when below. Linear phase: FIR 4096 (M/S processing; L/R-only band modes ignored), latency 2304.
Compressor detector is peak (or RMS option); Auto Makeup = half of `-thr*(1-1/ratio)`.

## Plugins
### `sonora.spectrum` - Spectrum Analyzer (Analysis)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | FFT Size |  | 0 | 3 | 2 (stepped) |
| 1 | Smoothing | % | 0 | 95 | 60 |
| 2 | Peak Hold |  | 0 | 1 | 1 (stepped) |
| 3 | Channel |  | 0 | 3 | 0 (stepped) |

### `sonora.scope` - Oscilloscope (Analysis)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Time | ms | 1 | 200 | 20 |
| 1 | Trigger |  | 0 | 1 | 1 (stepped) |
| 2 | Trigger Level |  | -1 | 1 | 0 |

### `sonora.gonio` - Goniometer (Analysis)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Decay | ms | 10 | 500 | 100 |
| 1 | Gain | dB | -24 | 24 | 0 |

### `sonora.phasemeter` - Phase / Correlation Meter (Analysis)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Window | ms | 50 | 3000 | 400 |

### `sonora.lufs` - Loudness Meter (LUFS) (Analysis)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Reset |  | 0 | 1 | 0 (stepped) |
| 1 | Target | LUFS | -36 | 0 | -14 |

### `sonora.tuner` - Tuner (Analysis)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Reference A4 | Hz | 400 | 480 | 440 |
| 1 | Min Freq | Hz | 20 | 200 | 40 |
| 2 | Max Freq | Hz | 400 | 4000 | 1500 |

### `sonora.delay` - Delay (Stereo/Ping-Pong/Tape) (Delay)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Mode |  | 0 | 2 | 0 (stepped) |
| 1 | Time L | ms | 1 | 2000 | 375 |
| 2 | Time R | ms | 1 | 2000 | 500 |
| 3 | Sync L |  | 0 | 14 | 0 (stepped) |
| 4 | Sync R |  | 0 | 14 | 0 (stepped) |
| 5 | Feedback | % | 0 | 100 | 40 |
| 6 | Low Cut | Hz | 20 | 2000 | 80 |
| 7 | High Cut | Hz | 500 | 20000 | 8000 |
| 8 | Mix | % | 0 | 100 | 30 |
| 9 | Modulation | % | 0 | 100 | 0 |
| 10 | Saturation | % | 0 | 100 | 0 |
| 11 | Cross Feedback | % | 0 | 100 | 0 |

### `sonora.reverb` - Reverb (Algorithmic FDN) (Reverb)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Size |  | 0.3 | 2.5 | 1 |
| 1 | Decay | s | 0.1 | 30 | 2.5 |
| 2 | Predelay | ms | 0 | 250 | 15 |
| 3 | Damping | Hz | 500 | 20000 | 7000 |
| 4 | Diffusion | % | 0 | 100 | 70 |
| 5 | Modulation | % | 0 | 100 | 30 |
| 6 | Early Refl | dB | -60 | 6 | -8 |
| 7 | Width | % | 0 | 100 | 100 |
| 8 | Mix | % | 0 | 100 | 30 |
| 9 | Low Cut | Hz | 20 | 1000 | 80 |
| 10 | High Cut | Hz | 1000 | 20000 | 12000 |
| 11 | Freeze |  | 0 | 1 | 0 (stepped) |
| 12 | Bass Decay x |  | 0.3 | 2 | 1 |

### `sonora.convolver` - Convolver (IR Loader) (Reverb)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Mix | % | 0 | 100 | 100 |
| 1 | Predelay | ms | 0 | 400 | 0 |
| 2 | IR Gain | dB | -24 | 24 | 0 |
| 3 | Trim | % | 1 | 100 | 100 |
| 4 | Low Cut | Hz | 20 | 1000 | 20 |
| 5 | High Cut | Hz | 1000 | 20000 | 20000 |
| 6 | Reverse |  | 0 | 1 | 0 (stepped) |
| 7 | Stretch | % | 25 | 400 | 100 |
| 8 | Normalize |  | 0 | 1 | 1 (stepped) |

### `sonora.convreverb` - Convolution Reverb (Reverb)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Mix | % | 0 | 100 | 30 |
| 1 | Predelay | ms | 0 | 400 | 10 |
| 2 | Decay | s | 0.2 | 8 | 2 |
| 3 | Size |  | 0.3 | 2 | 1 |
| 4 | Damping | Hz | 1000 | 20000 | 9000 |
| 5 | Type |  | 0 | 2 | 1 (stepped) |
| 6 | Low Cut | Hz | 20 | 1000 | 80 |
| 7 | High Cut | Hz | 1000 | 20000 | 14000 |
| 8 | Use Loaded IR |  | 0 | 1 | 1 (stepped) |
| 9 | Gain | dB | -24 | 24 | 0 |
| 10 | Width | % | 0 | 100 | 100 |

### `sonora.saturator` - Saturator (Distortion)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Drive | dB | 0 | 36 | 6 |
| 1 | Type |  | 0 | 5 | 0 (stepped) |
| 2 | Tone | Hz | 500 | 20000 | 20000 |
| 3 | Mix | % | 0 | 100 | 100 |
| 4 | Output | dB | -24 | 12 | 0 |
| 5 | Oversample |  | 0 | 1 | 1 (stepped) |
| 6 | Bias |  | -0.5 | 0.5 | 0 |

### `sonora.tape` - Tape Saturation (Distortion)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Drive | dB | 0 | 30 | 8 |
| 1 | Bias |  | 0 | 1 | 0.3 |
| 2 | HF Loss | Hz | 3000 | 20000 | 14000 |
| 3 | Head Bump | dB | 0 | 6 | 2 |
| 4 | Wow | % | 0 | 100 | 10 |
| 5 | Flutter | % | 0 | 100 | 10 |
| 6 | Hiss | dB | -90 | -40 | -90 |
| 7 | Mix | % | 0 | 100 | 100 |
| 8 | Output | dB | -24 | 12 | 0 |

### `sonora.tube` - Tube Saturation (Distortion)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Drive | dB | 0 | 36 | 10 |
| 1 | Bias |  | 0 | 1 | 0.35 |
| 2 | Tone | Hz | 1000 | 20000 | 12000 |
| 3 | Mix | % | 0 | 100 | 100 |
| 4 | Output | dB | -24 | 12 | 0 |
| 5 | Character |  | 0 | 1 | 0.5 |

### `sonora.bitcrusher` - Bitcrusher (Distortion)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Bits | bit | 1 | 24 | 8 |
| 1 | Downsample | x | 1 | 64 | 1 |
| 2 | Dither | % | 0 | 100 | 0 |
| 3 | Mix | % | 0 | 100 | 100 |
| 4 | Output | dB | -24 | 12 | 0 |
| 5 | Jitter | % | 0 | 100 | 0 |

### `sonora.waveshaper` - Waveshaper (Distortion)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Drive | dB | -12 | 36 | 0 |
| 1 | H2 |  | -1 | 1 | 0.3 |
| 2 | H3 |  | -1 | 1 | 0.2 |
| 3 | H4 |  | -1 | 1 | 0 |
| 4 | H5 |  | -1 | 1 | 0 |
| 5 | H6 |  | -1 | 1 | 0 |
| 6 | Use Table |  | 0 | 1 | 0 (stepped) |
| 7 | Mix | % | 0 | 100 | 100 |
| 8 | Output | dB | -24 | 12 | 0 |
| 9 | Tone | Hz | 1000 | 20000 | 20000 |

### `sonora.comp` - Compressor (Dynamics)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Threshold | dB | -60 | 0 | -18 |
| 1 | Ratio | :1 | 1 | 100 | 4 |
| 2 | Attack | ms | 0.01 | 250 | 10 |
| 3 | Release | ms | 5 | 2500 | 120 |
| 4 | Knee | dB | 0 | 24 | 6 |
| 5 | Makeup | dB | -12 | 36 | 0 |
| 6 | Auto Makeup |  | 0 | 1 | 0 (stepped) |
| 7 | Mix | % | 0 | 100 | 100 |
| 8 | Style |  | 0 | 2 | 0 (stepped) |
| 9 | Lookahead | ms | 0 | 10 | 0 |
| 10 | SC HPF | Hz | 20 | 1000 | 20 |
| 11 | External SC |  | 0 | 1 | 0 (stepped) |
| 12 | Stereo Link | % | 0 | 100 | 100 |
| 13 | Detector |  | 0 | 1 | 0 (stepped) |
| 14 | Output | dB | -24 | 24 | 0 |

### `sonora.mbcomp` - Multiband Compressor (Dynamics)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Xover 1 | Hz | 40 | 1000 | 120 |
| 1 | Xover 2 | Hz | 200 | 6000 | 800 |
| 2 | Xover 3 | Hz | 1000 | 16000 | 5000 |
| 3 | Output | dB | -24 | 24 | 0 |
| 4 | Mix | % | 0 | 100 | 100 |
| 5 | Band1 Thresh | dB | -60 | 0 | -20 |
| 6 | Band1 Ratio | :1 | 1 | 20 | 3 |
| 7 | Band1 Attack | ms | 0.1 | 200 | 10 |
| 8 | Band1 Release | ms | 10 | 1000 | 150 |
| 9 | Band1 Gain | dB | -24 | 24 | 0 |
| 10 | Band1 Bypass |  | 0 | 1 | 0 (stepped) |
| 11 | Band2 Thresh | dB | -60 | 0 | -20 |
| 12 | Band2 Ratio | :1 | 1 | 20 | 3 |
| 13 | Band2 Attack | ms | 0.1 | 200 | 8 |
| 14 | Band2 Release | ms | 10 | 1000 | 150 |
| 15 | Band2 Gain | dB | -24 | 24 | 0 |
| 16 | Band2 Bypass |  | 0 | 1 | 0 (stepped) |
| 17 | Band3 Thresh | dB | -60 | 0 | -20 |
| 18 | Band3 Ratio | :1 | 1 | 20 | 3 |
| 19 | Band3 Attack | ms | 0.1 | 200 | 6 |
| 20 | Band3 Release | ms | 10 | 1000 | 150 |
| 21 | Band3 Gain | dB | -24 | 24 | 0 |
| 22 | Band3 Bypass |  | 0 | 1 | 0 (stepped) |
| 23 | Band4 Thresh | dB | -60 | 0 | -20 |
| 24 | Band4 Ratio | :1 | 1 | 20 | 3 |
| 25 | Band4 Attack | ms | 0.1 | 200 | 4 |
| 26 | Band4 Release | ms | 10 | 1000 | 150 |
| 27 | Band4 Gain | dB | -24 | 24 | 0 |
| 28 | Band4 Bypass |  | 0 | 1 | 0 (stepped) |

### `sonora.limiter` - Limiter (True Peak) (Dynamics)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Input Gain | dB | 0 | 30 | 0 |
| 1 | Ceiling | dB | -20 | 0 | -1 |
| 2 | Release | ms | 1 | 1000 | 80 |
| 3 | Lookahead | ms | 0.5 | 10 | 3 |
| 4 | True Peak |  | 0 | 1 | 1 (stepped) |
| 5 | Output | dB | -12 | 12 | 0 |

### `sonora.gate` - Gate / Expander (Dynamics)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Threshold | dB | -90 | 0 | -45 |
| 1 | Range | dB | 0 | 90 | 60 |
| 2 | Attack | ms | 0.05 | 100 | 1 |
| 3 | Hold | ms | 0 | 1000 | 50 |
| 4 | Release | ms | 5 | 3000 | 150 |
| 5 | Ratio | :1 | 1 | 20 | 4 |
| 6 | Hysteresis | dB | 0 | 12 | 3 |
| 7 | SC LPF | Hz | 500 | 20000 | 20000 |
| 8 | SC HPF | Hz | 20 | 2000 | 20 |
| 9 | Lookahead | ms | 0 | 10 | 0 |
| 10 | External SC |  | 0 | 1 | 0 (stepped) |
| 11 | Mode |  | 0 | 1 | 0 (stepped) |

### `sonora.deesser` - De-esser (Dynamics)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Frequency | Hz | 2000 | 12000 | 6500 |
| 1 | Q |  | 0.3 | 4 | 1.2 |
| 2 | Threshold | dB | -60 | 0 | -30 |
| 3 | Ratio | :1 | 1 | 20 | 4 |
| 4 | Mode |  | 0 | 1 | 1 (stepped) |
| 5 | Attack | ms | 0.05 | 20 | 0.5 |
| 6 | Release | ms | 5 | 500 | 40 |
| 7 | Listen |  | 0 | 1 | 0 (stepped) |
| 8 | Max Reduction | dB | 0 | 24 | 12 |

### `sonora.transient` - Transient Shaper (Dynamics)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Attack | % | -100 | 100 | 0 |
| 1 | Sustain | % | -100 | 100 | 0 |
| 2 | Output | dB | -24 | 24 | 0 |
| 3 | Speed | ms | 5 | 100 | 30 |

### `sonora.gainride` - Gain Rider (Dynamics)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Target | dBFS | -40 | -3 | -18 |
| 1 | Range | dB | 0 | 24 | 12 |
| 2 | Speed | ms | 50 | 5000 | 600 |
| 3 | Gate | dB | -90 | -20 | -60 |
| 4 | Window | ms | 10 | 1000 | 200 |

### `sonora.ducker` - Sidechain Ducker (Dynamics)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Mode |  | 0 | 1 | 0 (stepped) |
| 1 | Threshold | dB | -60 | 0 | -30 |
| 2 | Depth | dB | 0 | 60 | 12 |
| 3 | Attack | ms | 0.1 | 100 | 5 |
| 4 | Hold | ms | 0 | 500 | 30 |
| 5 | Release | ms | 5 | 2000 | 200 |
| 6 | Rate | beats | 0.25 | 4 | 1 |
| 7 | Curve |  | 0.2 | 4 | 1.5 |

### `sonora.eq8` - Parametric EQ (8-band) (EQ)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Output Gain | dB | -24 | 24 | 0 |
| 1 | Linear Phase |  | 0 | 1 | 0 (stepped) |
| 2 | Analyzer |  | 0 | 1 | 1 (stepped) |
| 3 | B1 Enable |  | 0 | 1 | 0 (stepped) |
| 4 | B1 Type |  | 0 | 7 | 3 (stepped) |
| 5 | B1 Freq | Hz | 20 | 20000 | 60 |
| 6 | B1 Gain | dB | -24 | 24 | 0 |
| 7 | B1 Q |  | 0.1 | 18 | 0.71 |
| 8 | B1 Slope | step | 0 | 7 | 3 (stepped) |
| 9 | B1 Mode |  | 0 | 4 | 0 (stepped) |
| 10 | B1 Dyn Mode |  | 0 | 2 | 0 (stepped) |
| 11 | B1 Dyn Thresh | dB | -60 | 0 | -24 |
| 12 | B1 Dyn Knee | dB | 0.5 | 24 | 6 |
| 13 | B1 Dyn Speed | ms | 1 | 500 | 40 |
| 14 | B2 Enable |  | 0 | 1 | 1 (stepped) |
| 15 | B2 Type |  | 0 | 7 | 1 (stepped) |
| 16 | B2 Freq | Hz | 20 | 20000 | 150 |
| 17 | B2 Gain | dB | -24 | 24 | 0 |
| 18 | B2 Q |  | 0.1 | 18 | 0.71 |
| 19 | B2 Slope | step | 0 | 7 | 3 (stepped) |
| 20 | B2 Mode |  | 0 | 4 | 0 (stepped) |
| 21 | B2 Dyn Mode |  | 0 | 2 | 0 (stepped) |
| 22 | B2 Dyn Thresh | dB | -60 | 0 | -24 |
| 23 | B2 Dyn Knee | dB | 0.5 | 24 | 6 |
| 24 | B2 Dyn Speed | ms | 1 | 500 | 40 |
| 25 | B3 Enable |  | 0 | 1 | 1 (stepped) |
| 26 | B3 Type |  | 0 | 7 | 0 (stepped) |
| 27 | B3 Freq | Hz | 20 | 20000 | 400 |
| 28 | B3 Gain | dB | -24 | 24 | 0 |
| 29 | B3 Q |  | 0.1 | 18 | 0.71 |
| 30 | B3 Slope | step | 0 | 7 | 3 (stepped) |
| 31 | B3 Mode |  | 0 | 4 | 0 (stepped) |
| 32 | B3 Dyn Mode |  | 0 | 2 | 0 (stepped) |
| 33 | B3 Dyn Thresh | dB | -60 | 0 | -24 |
| 34 | B3 Dyn Knee | dB | 0.5 | 24 | 6 |
| 35 | B3 Dyn Speed | ms | 1 | 500 | 40 |
| 36 | B4 Enable |  | 0 | 1 | 1 (stepped) |
| 37 | B4 Type |  | 0 | 7 | 0 (stepped) |
| 38 | B4 Freq | Hz | 20 | 20000 | 1000 |
| 39 | B4 Gain | dB | -24 | 24 | 0 |
| 40 | B4 Q |  | 0.1 | 18 | 0.71 |
| 41 | B4 Slope | step | 0 | 7 | 3 (stepped) |
| 42 | B4 Mode |  | 0 | 4 | 0 (stepped) |
| 43 | B4 Dyn Mode |  | 0 | 2 | 0 (stepped) |
| 44 | B4 Dyn Thresh | dB | -60 | 0 | -24 |
| 45 | B4 Dyn Knee | dB | 0.5 | 24 | 6 |
| 46 | B4 Dyn Speed | ms | 1 | 500 | 40 |
| 47 | B5 Enable |  | 0 | 1 | 1 (stepped) |
| 48 | B5 Type |  | 0 | 7 | 0 (stepped) |
| 49 | B5 Freq | Hz | 20 | 20000 | 2500 |
| 50 | B5 Gain | dB | -24 | 24 | 0 |
| 51 | B5 Q |  | 0.1 | 18 | 0.71 |
| 52 | B5 Slope | step | 0 | 7 | 3 (stepped) |
| 53 | B5 Mode |  | 0 | 4 | 0 (stepped) |
| 54 | B5 Dyn Mode |  | 0 | 2 | 0 (stepped) |
| 55 | B5 Dyn Thresh | dB | -60 | 0 | -24 |
| 56 | B5 Dyn Knee | dB | 0.5 | 24 | 6 |
| 57 | B5 Dyn Speed | ms | 1 | 500 | 40 |
| 58 | B6 Enable |  | 0 | 1 | 1 (stepped) |
| 59 | B6 Type |  | 0 | 7 | 0 (stepped) |
| 60 | B6 Freq | Hz | 20 | 20000 | 5000 |
| 61 | B6 Gain | dB | -24 | 24 | 0 |
| 62 | B6 Q |  | 0.1 | 18 | 0.71 |
| 63 | B6 Slope | step | 0 | 7 | 3 (stepped) |
| 64 | B6 Mode |  | 0 | 4 | 0 (stepped) |
| 65 | B6 Dyn Mode |  | 0 | 2 | 0 (stepped) |
| 66 | B6 Dyn Thresh | dB | -60 | 0 | -24 |
| 67 | B6 Dyn Knee | dB | 0.5 | 24 | 6 |
| 68 | B6 Dyn Speed | ms | 1 | 500 | 40 |
| 69 | B7 Enable |  | 0 | 1 | 1 (stepped) |
| 70 | B7 Type |  | 0 | 7 | 2 (stepped) |
| 71 | B7 Freq | Hz | 20 | 20000 | 9000 |
| 72 | B7 Gain | dB | -24 | 24 | 0 |
| 73 | B7 Q |  | 0.1 | 18 | 0.71 |
| 74 | B7 Slope | step | 0 | 7 | 3 (stepped) |
| 75 | B7 Mode |  | 0 | 4 | 0 (stepped) |
| 76 | B7 Dyn Mode |  | 0 | 2 | 0 (stepped) |
| 77 | B7 Dyn Thresh | dB | -60 | 0 | -24 |
| 78 | B7 Dyn Knee | dB | 0.5 | 24 | 6 |
| 79 | B7 Dyn Speed | ms | 1 | 500 | 40 |
| 80 | B8 Enable |  | 0 | 1 | 0 (stepped) |
| 81 | B8 Type |  | 0 | 7 | 4 (stepped) |
| 82 | B8 Freq | Hz | 20 | 20000 | 16000 |
| 83 | B8 Gain | dB | -24 | 24 | 0 |
| 84 | B8 Q |  | 0.1 | 18 | 0.71 |
| 85 | B8 Slope | step | 0 | 7 | 3 (stepped) |
| 86 | B8 Mode |  | 0 | 4 | 0 (stepped) |
| 87 | B8 Dyn Mode |  | 0 | 2 | 0 (stepped) |
| 88 | B8 Dyn Thresh | dB | -60 | 0 | -24 |
| 89 | B8 Dyn Knee | dB | 0.5 | 24 | 6 |
| 90 | B8 Dyn Speed | ms | 1 | 500 | 40 |

### `sonora.chorus` - Chorus (Modulation)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Rate | Hz | 0.05 | 10 | 0.8 |
| 1 | Depth | ms | 0 | 10 | 3 |
| 2 | Delay | ms | 3 | 40 | 14 |
| 3 | Voices |  | 1 | 6 | 3 (stepped) |
| 4 | Spread | % | 0 | 100 | 80 |
| 5 | Mix | % | 0 | 100 | 50 |
| 6 | Sync |  | 0 | 14 | 0 (stepped) |
| 7 | Feedback | % | -50 | 50 | 0 |
| 8 | Hi Cut | Hz | 1000 | 20000 | 12000 |

### `sonora.flanger` - Flanger (Modulation)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Rate | Hz | 0.02 | 10 | 0.3 |
| 1 | Depth | ms | 0 | 10 | 2.5 |
| 2 | Manual | ms | 0.1 | 10 | 1.5 |
| 3 | Feedback | % | -95 | 95 | 60 |
| 4 | Mix | % | 0 | 100 | 50 |
| 5 | Stereo Phase | deg | 0 | 180 | 90 |
| 6 | Sync |  | 0 | 14 | 0 (stepped) |
| 7 | Through-zero |  | 0 | 1 | 0 (stepped) |

### `sonora.phaser` - Phaser (Modulation)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Rate | Hz | 0.02 | 10 | 0.4 |
| 1 | Depth | % | 0 | 100 | 70 |
| 2 | Center | Hz | 100 | 5000 | 800 |
| 3 | Feedback | % | -95 | 95 | 50 |
| 4 | Stages |  | 2 | 12 | 6 (stepped) |
| 5 | Mix | % | 0 | 100 | 50 |
| 6 | Stereo Phase | deg | 0 | 180 | 90 |
| 7 | Sync |  | 0 | 14 | 0 (stepped) |

### `sonora.tremolo` - Tremolo (Modulation)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Rate | Hz | 0.1 | 20 | 5 |
| 1 | Depth | % | 0 | 100 | 60 |
| 2 | Shape |  | 0 | 3 | 0 (stepped) |
| 3 | Stereo Phase | deg | 0 | 180 | 0 |
| 4 | Sync |  | 0 | 14 | 0 (stepped) |

### `sonora.vibrato` - Vibrato (Modulation)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Rate | Hz | 0.1 | 15 | 5 |
| 1 | Depth | cents | 0 | 100 | 25 |
| 2 | Sync |  | 0 | 14 | 0 (stepped) |
| 3 | Shape |  | 0 | 3 | 0 (stepped) |

### `sonora.autopan` - Auto-Pan (Modulation)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Rate | Hz | 0.05 | 20 | 1 |
| 1 | Depth | % | 0 | 100 | 80 |
| 2 | Shape |  | 0 | 3 | 0 (stepped) |
| 3 | Phase | deg | 0 | 360 | 0 |
| 4 | Sync |  | 0 | 14 | 0 (stepped) |

### `sonora.rotary` - Rotary Speaker (Modulation)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Speed |  | 0 | 2 | 1 (stepped) |
| 1 | Horn Slow | Hz | 0.2 | 2 | 0.8 |
| 2 | Horn Fast | Hz | 3 | 10 | 6.7 |
| 3 | Ramp | s | 0.2 | 6 | 1.5 |
| 4 | Crossover | Hz | 400 | 1500 | 800 |
| 5 | Horn Level | dB | -12 | 6 | 0 |
| 6 | Drum Level | dB | -12 | 6 | 0 |
| 7 | Doppler | % | 0 | 100 | 60 |
| 8 | Drive | dB | 0 | 18 | 3 |
| 9 | Mix | % | 0 | 100 | 100 |
| 10 | Distance | % | 0 | 100 | 50 |

### `sonora.piano` - Piano / Electric Piano (Physical Model) (Instrument, instrument)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Type |  | 0 | 1 | 0 (stepped) |
| 1 | Decay | s | 0.5 | 20 | 7 |
| 2 | Brightness |  | 0 | 1 | 0.55 |
| 3 | Hardness |  | 0 | 1 | 0.5 |
| 4 | Detune | ct | 0 | 10 | 1.5 |
| 5 | Release | s | 0.02 | 3 | 0.25 |
| 6 | Width |  | 0 | 1 | 0.5 |
| 7 | Body |  | 0 | 1 | 0.4 |
| 8 | Tremolo Rate | Hz | 0.5 | 10 | 5 |
| 9 | Tremolo Depth |  | 0 | 1 | 0 |
| 10 | Bark |  | 0 | 1 | 0.3 |
| 11 | Volume | dB | -36 | 6 | -4 |
| 12 | Bend Range | st | 0 | 24 | 2 (stepped) |

### `sonora.pitch` - Pitch Shifter (Pitch)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Semitones | st | -24 | 24 | 0 |
| 1 | Cents | ct | -100 | 100 | 0 |
| 2 | Formant Preserve |  | 0 | 1 | 0 (stepped) |
| 3 | Quality |  | 0 | 1 | 1 (stepped) |
| 4 | Mix | % | 0 | 100 | 100 |

### `sonora.harmonizer` - Harmonizer (Pitch)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Dry Level | dB | -60 | 6 | 0 |
| 1 | Quality |  | 0 | 1 | 1 (stepped) |
| 2 | Formant Preserve |  | 0 | 1 | 1 (stepped) |
| 3 | V1 Enable |  | 0 | 1 | 1 (stepped) |
| 4 | V1 Semitones | st | -24 | 24 | 4 |
| 5 | V1 Cents | ct | -100 | 100 | 0 |
| 6 | V1 Level | dB | -60 | 6 | -6 |
| 7 | V1 Pan |  | -1 | 1 | -0.6 |
| 8 | V2 Enable |  | 0 | 1 | 1 (stepped) |
| 9 | V2 Semitones | st | -24 | 24 | 7 |
| 10 | V2 Cents | ct | -100 | 100 | 0 |
| 11 | V2 Level | dB | -60 | 6 | -6 |
| 12 | V2 Pan |  | -1 | 1 | 0.6 |
| 13 | V3 Enable |  | 0 | 1 | 0 (stepped) |
| 14 | V3 Semitones | st | -24 | 24 | -5 |
| 15 | V3 Cents | ct | -100 | 100 | 0 |
| 16 | V3 Level | dB | -60 | 6 | -6 |
| 17 | V3 Pan |  | -1 | 1 | -0.6 |
| 18 | V4 Enable |  | 0 | 1 | 0 (stepped) |
| 19 | V4 Semitones | st | -24 | 24 | 12 |
| 20 | V4 Cents | ct | -100 | 100 | 0 |
| 21 | V4 Level | dB | -60 | 6 | -6 |
| 22 | V4 Pan |  | -1 | 1 | 0.6 |

### `sonora.autotune` - Pitch Corrector (Pitch)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Key |  | 0 | 11 | 0 (stepped) |
| 1 | Scale |  | 0 | 9 | 0 (stepped) |
| 2 | Retune Speed | ms | 0 | 500 | 40 |
| 3 | Amount | % | 0 | 100 | 100 |
| 4 | Formant Preserve |  | 0 | 1 | 1 (stepped) |
| 5 | Min Freq | Hz | 50 | 400 | 80 |
| 6 | Max Freq | Hz | 300 | 2000 | 1000 |
| 7 | Reference A4 | Hz | 415 | 466 | 440 |
| 8 | Quality |  | 0 | 1 | 0 (stepped) |
| 9 | Mix | % | 0 | 100 | 100 |
| 10 | Hold | ct | 0 | 100 | 20 |
| 11 | Note C |  | 0 | 1 | 1 (stepped) |
| 12 | Note C# |  | 0 | 1 | 1 (stepped) |
| 13 | Note D |  | 0 | 1 | 1 (stepped) |
| 14 | Note D# |  | 0 | 1 | 1 (stepped) |
| 15 | Note E |  | 0 | 1 | 1 (stepped) |
| 16 | Note F |  | 0 | 1 | 1 (stepped) |
| 17 | Note F# |  | 0 | 1 | 1 (stepped) |
| 18 | Note G |  | 0 | 1 | 1 (stepped) |
| 19 | Note G# |  | 0 | 1 | 1 (stepped) |
| 20 | Note A |  | 0 | 1 | 1 (stepped) |
| 21 | Note A# |  | 0 | 1 | 1 (stepped) |
| 22 | Note B |  | 0 | 1 | 1 (stepped) |

### `sonora.vocoder` - Vocoder (Pitch)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Bands |  | 8 | 32 | 16 (stepped) |
| 1 | Low Freq | Hz | 60 | 400 | 100 |
| 2 | High Freq | Hz | 3000 | 14000 | 9000 |
| 3 | Bandwidth |  | 0.5 | 4 | 1.5 |
| 4 | Formant Shift | st | -12 | 12 | 0 |
| 5 | Attack | ms | 0.5 | 50 | 3 |
| 6 | Release | ms | 2 | 300 | 30 |
| 7 | Carrier |  | 0 | 2 | 0 (stepped) |
| 8 | Pitch | st | 24 | 84 | 48 |
| 9 | Sibilance | dB | -60 | 0 | -24 |
| 10 | Dry | dB | -60 | 6 | -60 |
| 11 | Wet | dB | -24 | 12 | 0 |
| 12 | Detune | ct | 0 | 50 | 8 |

### `sonora.sampler` - Sampler (WAV/SFZ/SF2) (Instrument, instrument)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Volume | dB | -48 | 12 | 0 |
| 1 | Pan |  | -1 | 1 | 0 |
| 2 | Tune | ct | -1200 | 1200 | 0 |
| 3 | Attack Add | s | 0 | 4 | 0 |
| 4 | Release Add | s | 0 | 8 | 0 |
| 5 | Bend Range | st | 0 | 24 | 2 (stepped) |
| 6 | SF2 Preset |  | 0 | 255 | 0 (stepped) |
| 7 | Vel Curve |  | 0.5 | 2.5 | 1 |
| 8 | Key Switch |  | -1 | 127 | -1 (stepped) |
| 9 | Interpolation |  | 0 | 1 | 1 (stepped) |

### `sonora.drums` - Drum Machine (16 Pads) (Instrument, instrument)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Master | dB | -36 | 6 | -3 |
| 1 | Base Note |  | 0 | 112 | 36 (stepped) |
| 2 | Humanize | % | 0 | 100 | 0 |
| 3 | P1 Kick Level | dB | -48 | 6 | 0 |
| 4 | P1 Kick Pan |  | -1 | 1 | 0 |
| 5 | P1 Kick Pitch | st | -24 | 24 | 0 |
| 6 | P1 Kick Decay | s | 0.02 | 6 | 6 |
| 7 | P1 Kick Choke |  | 0 | 8 | 0 (stepped) |
| 8 | P1 Kick Drive | dB | 0 | 24 | 0 |
| 9 | P1 Kick LP | Hz | 200 | 20000 | 20000 |
| 10 | P1 Kick HP | Hz | 20 | 5000 | 20 |
| 11 | P2 Snare Level | dB | -48 | 6 | 0 |
| 12 | P2 Snare Pan |  | -1 | 1 | 0 |
| 13 | P2 Snare Pitch | st | -24 | 24 | 0 |
| 14 | P2 Snare Decay | s | 0.02 | 6 | 6 |
| 15 | P2 Snare Choke |  | 0 | 8 | 0 (stepped) |
| 16 | P2 Snare Drive | dB | 0 | 24 | 0 |
| 17 | P2 Snare LP | Hz | 200 | 20000 | 20000 |
| 18 | P2 Snare HP | Hz | 20 | 5000 | 20 |
| 19 | P3 ClHat Level | dB | -48 | 6 | 0 |
| 20 | P3 ClHat Pan |  | -1 | 1 | 0 |
| 21 | P3 ClHat Pitch | st | -24 | 24 | 0 |
| 22 | P3 ClHat Decay | s | 0.02 | 6 | 6 |
| 23 | P3 ClHat Choke |  | 0 | 8 | 1 (stepped) |
| 24 | P3 ClHat Drive | dB | 0 | 24 | 0 |
| 25 | P3 ClHat LP | Hz | 200 | 20000 | 20000 |
| 26 | P3 ClHat HP | Hz | 20 | 5000 | 20 |
| 27 | P4 OpHat Level | dB | -48 | 6 | 0 |
| 28 | P4 OpHat Pan |  | -1 | 1 | 0 |
| 29 | P4 OpHat Pitch | st | -24 | 24 | 0 |
| 30 | P4 OpHat Decay | s | 0.02 | 6 | 6 |
| 31 | P4 OpHat Choke |  | 0 | 8 | 1 (stepped) |
| 32 | P4 OpHat Drive | dB | 0 | 24 | 0 |
| 33 | P4 OpHat LP | Hz | 200 | 20000 | 20000 |
| 34 | P4 OpHat HP | Hz | 20 | 5000 | 20 |
| 35 | P5 Clap Level | dB | -48 | 6 | 0 |
| 36 | P5 Clap Pan |  | -1 | 1 | 0 |
| 37 | P5 Clap Pitch | st | -24 | 24 | 0 |
| 38 | P5 Clap Decay | s | 0.02 | 6 | 6 |
| 39 | P5 Clap Choke |  | 0 | 8 | 0 (stepped) |
| 40 | P5 Clap Drive | dB | 0 | 24 | 0 |
| 41 | P5 Clap LP | Hz | 200 | 20000 | 20000 |
| 42 | P5 Clap HP | Hz | 20 | 5000 | 20 |
| 43 | P6 TomL Level | dB | -48 | 6 | 0 |
| 44 | P6 TomL Pan |  | -1 | 1 | 0 |
| 45 | P6 TomL Pitch | st | -24 | 24 | 0 |
| 46 | P6 TomL Decay | s | 0.02 | 6 | 6 |
| 47 | P6 TomL Choke |  | 0 | 8 | 0 (stepped) |
| 48 | P6 TomL Drive | dB | 0 | 24 | 0 |
| 49 | P6 TomL LP | Hz | 200 | 20000 | 20000 |
| 50 | P6 TomL HP | Hz | 20 | 5000 | 20 |
| 51 | P7 TomM Level | dB | -48 | 6 | 0 |
| 52 | P7 TomM Pan |  | -1 | 1 | 0 |
| 53 | P7 TomM Pitch | st | -24 | 24 | 0 |
| 54 | P7 TomM Decay | s | 0.02 | 6 | 6 |
| 55 | P7 TomM Choke |  | 0 | 8 | 0 (stepped) |
| 56 | P7 TomM Drive | dB | 0 | 24 | 0 |
| 57 | P7 TomM LP | Hz | 200 | 20000 | 20000 |
| 58 | P7 TomM HP | Hz | 20 | 5000 | 20 |
| 59 | P8 TomH Level | dB | -48 | 6 | 0 |
| 60 | P8 TomH Pan |  | -1 | 1 | 0 |
| 61 | P8 TomH Pitch | st | -24 | 24 | 0 |
| 62 | P8 TomH Decay | s | 0.02 | 6 | 6 |
| 63 | P8 TomH Choke |  | 0 | 8 | 0 (stepped) |
| 64 | P8 TomH Drive | dB | 0 | 24 | 0 |
| 65 | P8 TomH LP | Hz | 200 | 20000 | 20000 |
| 66 | P8 TomH HP | Hz | 20 | 5000 | 20 |
| 67 | P9 Rim Level | dB | -48 | 6 | 0 |
| 68 | P9 Rim Pan |  | -1 | 1 | 0 |
| 69 | P9 Rim Pitch | st | -24 | 24 | 0 |
| 70 | P9 Rim Decay | s | 0.02 | 6 | 6 |
| 71 | P9 Rim Choke |  | 0 | 8 | 0 (stepped) |
| 72 | P9 Rim Drive | dB | 0 | 24 | 0 |
| 73 | P9 Rim LP | Hz | 200 | 20000 | 20000 |
| 74 | P9 Rim HP | Hz | 20 | 5000 | 20 |
| 75 | P10 Cowbell Level | dB | -48 | 6 | 0 |
| 76 | P10 Cowbell Pan |  | -1 | 1 | 0 |
| 77 | P10 Cowbell Pitch | st | -24 | 24 | 0 |
| 78 | P10 Cowbell Decay | s | 0.02 | 6 | 6 |
| 79 | P10 Cowbell Choke |  | 0 | 8 | 0 (stepped) |
| 80 | P10 Cowbell Drive | dB | 0 | 24 | 0 |
| 81 | P10 Cowbell LP | Hz | 200 | 20000 | 20000 |
| 82 | P10 Cowbell HP | Hz | 20 | 5000 | 20 |
| 83 | P11 Crash Level | dB | -48 | 6 | 0 |
| 84 | P11 Crash Pan |  | -1 | 1 | 0 |
| 85 | P11 Crash Pitch | st | -24 | 24 | 0 |
| 86 | P11 Crash Decay | s | 0.02 | 6 | 6 |
| 87 | P11 Crash Choke |  | 0 | 8 | 0 (stepped) |
| 88 | P11 Crash Drive | dB | 0 | 24 | 0 |
| 89 | P11 Crash LP | Hz | 200 | 20000 | 20000 |
| 90 | P11 Crash HP | Hz | 20 | 5000 | 20 |
| 91 | P12 Ride Level | dB | -48 | 6 | 0 |
| 92 | P12 Ride Pan |  | -1 | 1 | 0 |
| 93 | P12 Ride Pitch | st | -24 | 24 | 0 |
| 94 | P12 Ride Decay | s | 0.02 | 6 | 6 |
| 95 | P12 Ride Choke |  | 0 | 8 | 0 (stepped) |
| 96 | P12 Ride Drive | dB | 0 | 24 | 0 |
| 97 | P12 Ride LP | Hz | 200 | 20000 | 20000 |
| 98 | P12 Ride HP | Hz | 20 | 5000 | 20 |
| 99 | P13 Shaker Level | dB | -48 | 6 | 0 |
| 100 | P13 Shaker Pan |  | -1 | 1 | 0 |
| 101 | P13 Shaker Pitch | st | -24 | 24 | 0 |
| 102 | P13 Shaker Decay | s | 0.02 | 6 | 6 |
| 103 | P13 Shaker Choke |  | 0 | 8 | 0 (stepped) |
| 104 | P13 Shaker Drive | dB | 0 | 24 | 0 |
| 105 | P13 Shaker LP | Hz | 200 | 20000 | 20000 |
| 106 | P13 Shaker HP | Hz | 20 | 5000 | 20 |
| 107 | P14 Clave Level | dB | -48 | 6 | 0 |
| 108 | P14 Clave Pan |  | -1 | 1 | 0 |
| 109 | P14 Clave Pitch | st | -24 | 24 | 0 |
| 110 | P14 Clave Decay | s | 0.02 | 6 | 6 |
| 111 | P14 Clave Choke |  | 0 | 8 | 0 (stepped) |
| 112 | P14 Clave Drive | dB | 0 | 24 | 0 |
| 113 | P14 Clave LP | Hz | 200 | 20000 | 20000 |
| 114 | P14 Clave HP | Hz | 20 | 5000 | 20 |
| 115 | P15 Kick2 Level | dB | -48 | 6 | 0 |
| 116 | P15 Kick2 Pan |  | -1 | 1 | 0 |
| 117 | P15 Kick2 Pitch | st | -24 | 24 | 0 |
| 118 | P15 Kick2 Decay | s | 0.02 | 6 | 6 |
| 119 | P15 Kick2 Choke |  | 0 | 8 | 0 (stepped) |
| 120 | P15 Kick2 Drive | dB | 0 | 24 | 0 |
| 121 | P15 Kick2 LP | Hz | 200 | 20000 | 20000 |
| 122 | P15 Kick2 HP | Hz | 20 | 5000 | 20 |
| 123 | P16 Snap Level | dB | -48 | 6 | 0 |
| 124 | P16 Snap Pan |  | -1 | 1 | 0 |
| 125 | P16 Snap Pitch | st | -24 | 24 | 0 |
| 126 | P16 Snap Decay | s | 0.02 | 6 | 6 |
| 127 | P16 Snap Choke |  | 0 | 8 | 0 (stepped) |
| 128 | P16 Snap Drive | dB | 0 | 24 | 0 |
| 129 | P16 Snap LP | Hz | 200 | 20000 | 20000 |
| 130 | P16 Snap HP | Hz | 20 | 5000 | 20 |

### `sonora.synth` - Synth (Wavetable/Subtractive) (Instrument, instrument)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Osc1 Wave |  | 0 | 7 | 2 |
| 1 | Osc1 Octave | oct | -3 | 3 | 0 (stepped) |
| 2 | Osc1 Semi | st | -12 | 12 | 0 (stepped) |
| 3 | Osc1 Fine | ct | -100 | 100 | 0 |
| 4 | Osc1 Level |  | 0 | 1 | 0.8 |
| 5 | Osc2 Wave |  | 0 | 7 | 3 |
| 6 | Osc2 Octave | oct | -3 | 3 | 0 (stepped) |
| 7 | Osc2 Semi | st | -12 | 12 | 0 (stepped) |
| 8 | Osc2 Fine | ct | -100 | 100 | 7 |
| 9 | Osc2 Level |  | 0 | 1 | 0 |
| 10 | Sub Level |  | 0 | 1 | 0 |
| 11 | Noise Level |  | 0 | 1 | 0 |
| 12 | Unison Voices |  | 1 | 7 | 1 (stepped) |
| 13 | Unison Detune | ct | 0 | 100 | 15 |
| 14 | Unison Spread |  | 0 | 1 | 0.6 |
| 15 | Filter Mode |  | 0 | 2 | 0 (stepped) |
| 16 | Cutoff | Hz | 20 | 20000 | 8000 |
| 17 | Resonance |  | 0.5 | 12 | 0.8 |
| 18 | Filter Env Amt | oct | -6 | 6 | 2 |
| 19 | Key Track |  | 0 | 1 | 0.3 |
| 20 | Drive | dB | 0 | 24 | 0 |
| 21 | 24dB |  | 0 | 1 | 1 (stepped) |
| 22 | Amp Attack | s | 0.001 | 5 | 0.005 |
| 23 | Amp Decay | s | 0.005 | 5 | 0.3 |
| 24 | Amp Sustain |  | 0 | 1 | 0.7 |
| 25 | Amp Release | s | 0.005 | 8 | 0.25 |
| 26 | Flt Attack | s | 0.001 | 5 | 0.005 |
| 27 | Flt Decay | s | 0.005 | 5 | 0.4 |
| 28 | Flt Sustain |  | 0 | 1 | 0.3 |
| 29 | Flt Release | s | 0.005 | 8 | 0.3 |
| 30 | LFO1 Rate | Hz | 0.05 | 30 | 5 |
| 31 | LFO1 Shape |  | 0 | 3 | 0 (stepped) |
| 32 | LFO2 Rate | Hz | 0.05 | 30 | 0.5 |
| 33 | LFO2 Shape |  | 0 | 3 | 1 (stepped) |
| 34 | Glide | s | 0 | 2 | 0 |
| 35 | Mono |  | 0 | 1 | 0 (stepped) |
| 36 | Bend Range | st | 0 | 24 | 2 (stepped) |
| 37 | Volume | dB | -36 | 6 | -6 |
| 38 | Arp On |  | 0 | 1 | 0 (stepped) |
| 39 | Arp Mode |  | 0 | 4 | 0 (stepped) |
| 40 | Arp Rate |  | 1 | 14 | 5 (stepped) |
| 41 | Arp Octaves |  | 1 | 4 | 1 (stepped) |
| 42 | Arp Gate |  | 0.1 | 1 | 0.6 |
| 43 | Mod1 Source |  | 0 | 7 | 1 (stepped) |
| 44 | Mod1 Dest |  | 0 | 8 | 1 (stepped) |
| 45 | Mod1 Amount |  | -1 | 1 | 0 |
| 46 | Mod2 Source |  | 0 | 7 | 0 (stepped) |
| 47 | Mod2 Dest |  | 0 | 8 | 0 (stepped) |
| 48 | Mod2 Amount |  | -1 | 1 | 0 |
| 49 | Mod3 Source |  | 0 | 7 | 0 (stepped) |
| 50 | Mod3 Dest |  | 0 | 8 | 0 (stepped) |
| 51 | Mod3 Amount |  | -1 | 1 | 0 |
| 52 | Mod4 Source |  | 0 | 7 | 0 (stepped) |
| 53 | Mod4 Dest |  | 0 | 8 | 0 (stepped) |
| 54 | Mod4 Amount |  | -1 | 1 | 0 |

### `sonora.fm` - FM Synth (4-Op) (Instrument, instrument)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Algorithm |  | 0 | 7 | 0 (stepped) |
| 1 | Feedback |  | 0 | 1 | 0.2 |
| 2 | Volume | dB | -36 | 6 | -8 |
| 3 | Bend Range | st | 0 | 24 | 2 (stepped) |
| 4 | Vel Sens |  | 0 | 1 | 0.7 |
| 5 | LFO Rate | Hz | 0.1 | 20 | 5 |
| 6 | LFO Pitch | ct | 0 | 100 | 0 |
| 7 | Pan Spread |  | 0 | 1 | 0.2 |
| 8 | Op1 Ratio | x | 0.25 | 16 | 1 |
| 9 | Op1 Fine | ct | -50 | 50 | 0 |
| 10 | Op1 Level |  | 0 | 1 | 1 |
| 11 | Op1 Attack | s | 0.001 | 4 | 0.005 |
| 12 | Op1 Decay | s | 0.01 | 6 | 1 |
| 13 | Op1 Sustain |  | 0 | 1 | 0.6 |
| 14 | Op1 Release | s | 0.01 | 8 | 0.3 |
| 15 | Op2 Ratio | x | 0.25 | 16 | 1 |
| 16 | Op2 Fine | ct | -50 | 50 | 0 |
| 17 | Op2 Level |  | 0 | 1 | 0.6 |
| 18 | Op2 Attack | s | 0.001 | 4 | 0.005 |
| 19 | Op2 Decay | s | 0.01 | 6 | 0.5 |
| 20 | Op2 Sustain |  | 0 | 1 | 0.3 |
| 21 | Op2 Release | s | 0.01 | 8 | 0.3 |
| 22 | Op3 Ratio | x | 0.25 | 16 | 2 |
| 23 | Op3 Fine | ct | -50 | 50 | 0 |
| 24 | Op3 Level |  | 0 | 1 | 0.5 |
| 25 | Op3 Attack | s | 0.001 | 4 | 0.005 |
| 26 | Op3 Decay | s | 0.01 | 6 | 0.5 |
| 27 | Op3 Sustain |  | 0 | 1 | 0.3 |
| 28 | Op3 Release | s | 0.01 | 8 | 0.3 |
| 29 | Op4 Ratio | x | 0.25 | 16 | 3 |
| 30 | Op4 Fine | ct | -50 | 50 | 0 |
| 31 | Op4 Level |  | 0 | 1 | 0.4 |
| 32 | Op4 Attack | s | 0.001 | 4 | 0.005 |
| 33 | Op4 Decay | s | 0.01 | 6 | 0.5 |
| 34 | Op4 Sustain |  | 0 | 1 | 0.3 |
| 35 | Op4 Release | s | 0.01 | 8 | 0.3 |

### `sonora.organ` - Organ (Drawbars) (Instrument, instrument)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Drawbar 16' |  | 0 | 8 | 8 (stepped) |
| 1 | Drawbar 5 1/3' |  | 0 | 8 | 8 (stepped) |
| 2 | Drawbar 8' |  | 0 | 8 | 8 (stepped) |
| 3 | Drawbar 4' |  | 0 | 8 | 0 (stepped) |
| 4 | Drawbar 2 2/3' |  | 0 | 8 | 0 (stepped) |
| 5 | Drawbar 2' |  | 0 | 8 | 0 (stepped) |
| 6 | Drawbar 1 3/5' |  | 0 | 8 | 0 (stepped) |
| 7 | Drawbar 1 1/3' |  | 0 | 8 | 0 (stepped) |
| 8 | Drawbar 1' |  | 0 | 8 | 0 (stepped) |
| 9 | Percussion |  | 0 | 1 | 0 (stepped) |
| 10 | Perc Harmonic |  | 0 | 1 | 0 (stepped) |
| 11 | Perc Decay |  | 0 | 1 | 0 (stepped) |
| 12 | Key Click |  | 0 | 1 | 0.3 |
| 13 | Vibrato Depth |  | 0 | 1 | 0.3 |
| 14 | Vibrato Rate | Hz | 4 | 9 | 6.5 |
| 15 | Drive | dB | 0 | 24 | 3 |
| 16 | Volume | dB | -36 | 6 | -6 |
| 17 | Release | s | 0.005 | 1 | 0.03 |

### `sonora.utility` - Utility (Gain/Phase/Width/Mono) (Utility)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Gain | dB | -60 | 24 | 0 |
| 1 | Pan |  | -1 | 1 | 0 |
| 2 | Width | % | 0 | 200 | 100 |
| 3 | Invert L |  | 0 | 1 | 0 (stepped) |
| 4 | Invert R |  | 0 | 1 | 0 (stepped) |
| 5 | Mono |  | 0 | 1 | 0 (stepped) |
| 6 | Swap L/R |  | 0 | 1 | 0 (stepped) |
| 7 | Mute |  | 0 | 1 | 0 (stepped) |
| 8 | DC Filter |  | 0 | 1 | 0 (stepped) |
| 9 | Mid Gain | dB | -24 | 24 | 0 |
| 10 | Side Gain | dB | -24 | 24 | 0 |

### `sonora.imager` - Stereo Imager (Utility)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Width Low | % | 0 | 200 | 0 |
| 1 | Width Mid | % | 0 | 200 | 100 |
| 2 | Width High | % | 0 | 200 | 120 |
| 3 | Xover 1 | Hz | 50 | 1000 | 200 |
| 4 | Xover 2 | Hz | 1000 | 12000 | 4000 |
| 5 | Balance |  | -1 | 1 | 0 |
| 6 | Output | dB | -12 | 12 | 0 |
| 7 | Correlation Safe |  | 0 | 1 | 0 (stepped) |

### `sonora.channelstrip` - Channel Strip (Utility)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Input Gain | dB | -24 | 24 | 0 |
| 1 | Phase |  | 0 | 1 | 0 (stepped) |
| 2 | HPF | Hz | 20 | 600 | 20 |
| 3 | Gate Thresh | dB | -80 | 0 | -80 |
| 4 | Comp Thresh | dB | -40 | 0 | 0 |
| 5 | Comp Ratio | :1 | 1 | 20 | 3 |
| 6 | Comp Attack | ms | 0.1 | 100 | 10 |
| 7 | Comp Release | ms | 10 | 1000 | 120 |
| 8 | Comp Makeup | dB | 0 | 24 | 0 |
| 9 | Low Gain | dB | -15 | 15 | 0 |
| 10 | Low Freq | Hz | 30 | 400 | 100 |
| 11 | LowMid Gain | dB | -15 | 15 | 0 |
| 12 | LowMid Freq | Hz | 100 | 2000 | 400 |
| 13 | LowMid Q |  | 0.3 | 8 | 1 |
| 14 | HighMid Gain | dB | -15 | 15 | 0 |
| 15 | HighMid Freq | Hz | 800 | 12000 | 3000 |
| 16 | HighMid Q |  | 0.3 | 8 | 1 |
| 17 | High Gain | dB | -15 | 15 | 0 |
| 18 | High Freq | Hz | 2000 | 18000 | 8000 |
| 19 | Drive | dB | 0 | 24 | 0 |
| 20 | Pan |  | -1 | 1 | 0 |
| 21 | Fader | dB | -60 | 12 | 0 |
| 22 | EQ Before Comp |  | 0 | 1 | 0 (stepped) |

### `sonora.filter` - Filter (Multimode + Envelope) (Filter)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Mode |  | 0 | 8 | 0 (stepped) |
| 1 | Cutoff | Hz | 20 | 20000 | 1000 |
| 2 | Resonance |  | 0.5 | 20 | 1 |
| 3 | Drive | dB | 0 | 24 | 0 |
| 4 | Env Amount | oct | -6 | 6 | 0 |
| 5 | Env Attack | ms | 0.1 | 200 | 5 |
| 6 | Env Release | ms | 5 | 2000 | 150 |
| 7 | LFO Rate | Hz | 0.05 | 20 | 1 |
| 8 | LFO Depth | oct | 0 | 4 | 0 |
| 9 | LFO Sync |  | 0 | 14 | 0 (stepped) |
| 10 | Mix | % | 0 | 100 | 100 |
| 11 | External SC |  | 0 | 1 | 0 (stepped) |
| 12 | Env Sens | dB | 0 | 40 | 0 |

### `sonora.testtone` - Test Tone Generator (Generator)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Waveform |  | 0 | 9 | 0 (stepped) |
| 1 | Frequency | Hz | 20 | 20000 | 1000 |
| 2 | Level | dBFS | -90 | 0 | -18 |
| 3 | Pan |  | -1 | 1 | 0 |
| 4 | Channel |  | 0 | 2 | 0 (stepped) |
| 5 | Sweep Time | s | 0.5 | 30 | 5 |
| 6 | Enabled |  | 0 | 1 | 1 (stepped) |
| 7 | Add To Input |  | 0 | 1 | 0 (stepped) |

### `sonora.noisegen` - Noise Generator (Generator)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Color |  | 0 | 3 | 0 (stepped) |
| 1 | Level | dBFS | -90 | 0 | -24 |
| 2 | Stereo |  | 0 | 1 | 1 (stepped) |
| 3 | Low Cut | Hz | 20 | 2000 | 20 |
| 4 | High Cut | Hz | 200 | 20000 | 20000 |
| 5 | Gate Rate | Hz | 0 | 30 | 0 |
| 6 | Add To Input |  | 0 | 1 | 0 (stepped) |

### `sonora.metronome` - Metronome Click (Generator)

| id | param | unit | min | max | default |
|---|---|---|---|---|---|
| 0 | Level | dB | -60 | 6 | -6 |
| 1 | Sound |  | 0 | 3 | 0 (stepped) |
| 2 | Accent | dB | 0 | 12 | 4 |
| 3 | Subdivision |  | 1 | 4 | 1 (stepped) |
| 4 | Pitch | Hz | 400 | 3000 | 1000 |
| 5 | Play When Stopped |  | 0 | 1 | 0 (stepped) |
| 6 | Count In Beats |  | 0 | 8 | 0 (stepped) |
| 7 | Pan |  | -1 | 1 | 0 |

