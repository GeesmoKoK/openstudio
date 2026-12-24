# Project model (JSON schema, source: Sonora Model.kt)
```kotlin
package com.sonora.model

import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject

/** Current JSON schema version written to `schemaVersion`. */
const val SCHEMA_VERSION = 1

/** Forward-compat bag present on every entity: unknown / foreign (e.g. REAPER) data is preserved here. */
typealias Extra = Map<String, JsonElement>

// ===================================================================================================
// Project
// ===================================================================================================

/**
 * Root of the project. Positions on markers/regions/clips/automation carry a [TimeBase] (seconds or quarter notes).
 * Colors are ARGB ints (null = default). Gains are linear (1.0 = 0 dB). Pan -1..1.
 * Tempo envelope == [tempoMap]. Track order == order of [tracks] (folders via [Track.parentId]).
 */
@Serializable
data class Project(
    val schemaVersion: Int = SCHEMA_VERSION,
    val id: String = newId("prj"),
    val name: String = "Untitled",
    val sampleRate: Int = 48000,
    val bitDepth: Int = 24,
    val tempoMap: TempoMap = TempoMap(),
    val tracks: List<Track> = emptyList(),
    val master: Track = Track.defaultMaster(),
    /** Optional monitor/control-room bus. */
    val monitor: Track? = null,
    val markers: List<Marker> = emptyList(),
    /** Ranges and arranger sections. */
    val regions: List<Region> = emptyList(),
    val loop: TimeRange? = null,
    val punch: TimeRange? = null,
    val timeSelection: TimeRange? = null,
    val keyEvents: List<KeyEvent> = emptyList(),
    val chords: List<ChordEvent> = emptyList(),
    /** Free-form project notes (REAPER "project notes", lyrics, setlist info...). */
    val notes: String = "",
    val render: RenderSettings = RenderSettings(),
    val metadata: Metadata = Metadata(),
    val groups: List<Group> = emptyList(),
    val snapshots: List<Snapshot> = emptyList(),
    val pool: MediaPool = MediaPool(),
    /** Shared (pooled) MIDI sources referenced by [SourceRef.midiId]. */
    val midiPool: List<MidiSource> = emptyList(),
    val drumMaps: List<DrumMap> = emptyList(),
    val grooves: List<Groove> = emptyList(),
    val transport: TransportSettings = TransportSettings(),
    /** Mixer pan law for mono sources panned into stereo (engine default: constant power -3 dB). */
    val panLaw: PanLaw = PanLaw.CONST_POWER_3DB,
    /** Absolute project folder at runtime (relative media paths resolve against it); null = paths are absolute. */
    val root: String? = null,
    /** Where/how new takes are written. */
    val recording: RecordSettings = RecordSettings(),
    val view: ViewState = ViewState(),
    val createdAt: Long = 0L,
    val modifiedAt: Long = 0L,
    val appVersion: String = "",
    val extra: Extra = emptyMap(),
)

@Serializable
data class TimeRange(val start: Double, val end: Double, val enabled: Boolean = true, val timeBase: TimeBase = TimeBase.TIME, val extra: Extra = emptyMap()) {
    val length: Double get() = end - start
}

@Serializable
enum class MarkerKind { MARKER, CUE, CD_TRACK, CHORD, TEMPO_NOTE, SCRIPT }

@Serializable
data class Marker(
    val id: String = newId("mrk"),
    val name: String = "",
    val position: Double,
    val timeBase: TimeBase = TimeBase.TIME,
    val color: Int? = null,
    val kind: MarkerKind = MarkerKind.MARKER,
    /** Optional user-visible number (REAPER marker index, 1-9 jump keys). */
    val number: Int? = null,
    val locked: Boolean = false,
    val extra: Extra = emptyMap(),
)

@Serializable
enum class RegionKind { RANGE, SECTION, LOOP, PUNCH, CD, RENDER }

/** A named range ("region" in REAPER, "range" in Ardour) or an arranger section (Studio One / Ableton locators). */
@Serializable
data class Region(
    val id: String = newId("reg"),
    val name: String = "",
    val start: Double,
    val end: Double,
    val timeBase: TimeBase = TimeBase.TIME,
    val color: Int? = null,
    val kind: RegionKind = RegionKind.RANGE,
    val number: Int? = null,
    val extra: Extra = emptyMap(),
)

@Serializable
data class KeyEvent(val position: Double, val timeBase: TimeBase = TimeBase.BEATS, val root: Int = 0, val scale: String = "major", val extra: Extra = emptyMap())

@Serializable
data class ChordEvent(
    val id: String = newId("chd"), val position: Double, val timeBase: TimeBase = TimeBase.BEATS,
    val text: String = "", val root: Int? = null, val quality: String? = null, val bass: Int? = null, val extra: Extra = emptyMap(),
)

@Serializable
data class TransportSettings(
    val cursor: Double = 0.0,
    val metronome: Boolean = false,
    val countInBars: Int = 0,
    val clickGain: Double = 0.5,
    val clickAccentGain: Double = 1.0,
    val clickDuringRecordOnly: Boolean = false,
    val followPlayhead: Boolean = true,
    val preRollSeconds: Double = 0.0,
    /** Seconds of input kept before the record start (retroactive pre-record). */
    val preRecordSeconds: Double = 0.0,
    /** Custom click / accent click sample (path, relative to [Project.root] or absolute); null = synthesized click. */
    val clickSample: String? = null,
    val clickAccentSample: String? = null,
    val extra: Extra = emptyMap(),
)

@Serializable enum class PanLaw { CONST_POWER_3DB, LINEAR_6DB, COMPROMISE_4_5DB, BALANCE_0DB }
@Serializable enum class RecordFormat { WAV, FLAC }

/** [dir] relative to [Project.root] (or absolute); null = engine default (`<root>/Media`). */
@Serializable
data class RecordSettings(val dir: String? = null, val format: RecordFormat = RecordFormat.WAV, val bits: Int = 24, val extra: Extra = emptyMap())

@Serializable
data class ViewState(
    val pixelsPerSecond: Double = 100.0, val scrollSeconds: Double = 0.0, val trackScroll: Double = 0.0,
    val selectedTrackIds: List<String> = emptyList(), val selectedClipIds: List<String> = emptyList(),
    val snapGridQn: Double = 0.25, val snapEnabled: Boolean = true, val extra: Extra = emptyMap(),
)

@Serializable
data class Metadata(
    val title: String = "", val artist: String = "", val album: String = "", val albumArtist: String = "",
    val genre: String = "", val year: String = "", val trackNumber: String = "", val comment: String = "",
    val composer: String = "", val publisher: String = "", val copyright: String = "", val isrc: String = "",
    val custom: Map<String, String> = emptyMap(), val extra: Extra = emptyMap(),
)

/** Named project state snapshot (Ardour-style). [data] is the project JSON without snapshots. */
@Serializable
data class Snapshot(val id: String = newId("snp"), val name: String, val createdAt: Long = 0L, val data: JsonObject, val extra: Extra = emptyMap())

// ===================================================================================================
// Render
// ===================================================================================================

@Serializable enum class RenderFormat { WAV, AIFF, FLAC, MP3, OGG, OPUS }
@Serializable enum class RenderSource { MASTER, STEMS, SELECTED_TRACKS, MASTER_AND_STEMS, REGIONS }
@Serializable enum class RenderBounds { PROJECT, TIME_SELECTION, LOOP, ALL_REGIONS, SELECTED_REGIONS, CUSTOM }

@Serializable
data class RenderSettings(
    val dir: String = "",
    /** Wildcards: $project $track $region $date $index. */
    val filePattern: String = "\$project",
    val format: RenderFormat = RenderFormat.WAV,
    /** 0 = project rate. */
    val sampleRate: Int = 0,
    val bitDepth: Int = 24,
    val channels: Int = 2,
    val source: RenderSource = RenderSource.MASTER,
    val bounds: RenderBounds = RenderBounds.PROJECT,
    val customStart: Double = 0.0,
    val customEnd: Double = 0.0,
    val tailSeconds: Double = 0.0,
    val normalize: Boolean = false,
    val normalizeTargetLufs: Double = -14.0,
    val normalizePeakDb: Double = -1.0,
    val dither: Boolean = false,
    val bitrateKbps: Int = 192,
    val embedMetadata: Boolean = true,
    val realtime: Boolean = false,
    val extra: Extra = emptyMap(),
)

// ===================================================================================================
// Media pool
// ===================================================================================================

/**
 * Reference to an audio file. [path] is relative to the project root ('/'-separated) or absolute.
 * In a `.sonora` archive embedded media lives in `pool/` and [embedded] is true.
 */
@Serializable
data class AudioSource(
    val id: String = newId("src"),
    val name: String = "",
    val path: String,
    val sampleRate: Int = 0,
    val channels: Int = 0,
    val lengthFrames: Long = 0,
    val bitDepth: Int = 0,
    val format: String = "",
    val sizeBytes: Long = 0,
    val sha256: String? = null,
    val embedded: Boolean = false,
    /** Original absolute path at import time, used as a relink hint. */
    val originalPath: String? = null,
    val bpm: Double? = null,
    val rootNote: Int? = null,
    val extra: Extra = emptyMap(),
) {
    val lengthSeconds: Double get() = if (sampleRate > 0) lengthFrames.toDouble() / sampleRate else 0.0
}

@Serializable
data class MediaPool(val sources: List<AudioSource> = emptyList(), val extra: Extra = emptyMap()) {
    fun get(id: String): AudioSource? = sources.firstOrNull { it.id == id }
}

// ===================================================================================================
// Tracks
// ===================================================================================================

@Serializable enum class TrackKind { AUDIO, MIDI, INSTRUMENT, BUS, GROUP, FOLDER, AUX, VCA, MASTER, MONITOR }
@Serializable enum class PanMode { BALANCE, STEREO, DUAL, BINAURAL, MONO }
@Serializable enum class SoloMode { IN_PLACE, AFL, PFL }
@Serializable enum class RecMode { INPUT, OUTPUT, OUTPUT_LATENCY_COMP, MIDI_OVERDUB, MIDI_REPLACE, MIDI_TOUCH_REPLACE, DISABLED }
@Serializable enum class MonitorMode { AUTO, ON, OFF }
@Serializable enum class AutomationMode { OFF, READ, WRITE, TOUCH, LATCH, TRIM }
@Serializable enum class FolderCompact { NORMAL, SMALL, COLLAPSED }

@Serializable enum class InputKind { NONE, AUDIO_HW, MIDI_DEVICE, MIDI_ALL, TRACK }
@Serializable enum class OutputKind { PARENT, MASTER, TRACK, HARDWARE, NONE }

/** Contiguous channel range: [start] (0-based) and [count]. */
@Serializable
data class ChannelSpan(val start: Int = 0, val count: Int = 2)

@Serializable
data class InputRef(
    val kind: InputKind = InputKind.NONE,
    /** Hardware audio input channels (AUDIO_HW). */
    val hw: ChannelSpan? = null,
    val midiDeviceId: String? = null,
    /** 0 = all channels, 1..16. */
    val midiChannel: Int = 0,
    val sourceTrackId: String? = null,
    val extra: Extra = emptyMap(),
)

@Serializable
data class OutputRoute(
    val kind: OutputKind = OutputKind.PARENT,
    val targetTrackId: String? = null,
    val hw: ChannelSpan? = null,
    val extra: Extra = emptyMap(),
)

@Serializable
data class TrackLane(val id: String = newId("lan"), val name: String = "", val muted: Boolean = false, val solo: Boolean = false, val extra: Extra = emptyMap())

/**
 * Any track: audio, MIDI, instrument, bus, group, folder, aux return, VCA, master, monitor.
 * Folder hierarchy via [parentId] (a track whose id is some other track's parentId is a folder/bus parent).
 * VCA tracks scale the tracks that list their id in [vcaIds]; groups are listed in [groupIds].
 */
@Serializable
data class Track(
    val id: String = newId("trk"),
    val name: String = "",
    val kind: TrackKind = TrackKind.AUDIO,
    val color: Int? = null,
    val icon: String? = null,
    val height: Double = 80.0,
    val parentId: String? = null,
    val folderCompact: FolderCompact = FolderCompact.NORMAL,
    val volume: Double = 1.0,
    val pan: Double = 0.0,
    /** Second pan for DUAL mode. */
    val panR: Double = 0.0,
    val panMode: PanMode = PanMode.BALANCE,
    val width: Double = 1.0,
    val trim: Double = 1.0,
    val phaseInvert: Boolean = false,
    /** Per-channel polarity inversion bitmask (bit n = channel n); [phaseInvert] flips all. */
    val phaseMask: Int = 0,
    val mute: Boolean = false,
    val solo: Boolean = false,
    val soloSafe: Boolean = false,
    val soloMode: SoloMode = SoloMode.IN_PLACE,
    val recArm: Boolean = false,
    val recMode: RecMode = RecMode.INPUT,
    val monitor: MonitorMode = MonitorMode.AUTO,
    val input: InputRef = InputRef(),
    val output: OutputRoute = OutputRoute(),
    val channels: Int = 2,
    val fx: FxChain = FxChain(),
    val sends: List<Send> = emptyList(),
    val groupIds: List<String> = emptyList(),
    val vcaIds: List<String> = emptyList(),
    val automation: List<AutomationLane> = emptyList(),
    val automationMode: AutomationMode = AutomationMode.READ,
    /** Playback offset in seconds (REAPER track playback offset / Ardour delay). */
    val playbackOffset: Double = 0.0,
    /** Free item positioning / fixed lanes (comping). */
    val freeItemPositioning: Boolean = false,
    val lanes: List<TrackLane> = emptyList(),
    val clips: List<Clip> = emptyList(),
    val drumMapId: String? = null,
    /** MIDI note names (pitch -> label) for this track. */
    val noteNames: Map<Int, String> = emptyMap(),
    /** MIDI channel filter bitmask for playback (0 = all). */
    val midiChannelMask: Int = 0,
    /** Live MIDI input transform: semitones, remap all input to channel (0..15, -1 = keep), MPE input. */
    val midiTranspose: Int = 0,
    val midiRemapChannel: Int = -1,
    val mpe: Boolean = false,
    val locked: Boolean = false,
    val hidden: Boolean = false,
    val extra: Extra = emptyMap(),
) {
    companion object {
        fun defaultMaster() = Track(id = "master", name = "Master", kind = TrackKind.MASTER, output = OutputRoute(OutputKind.HARDWARE, hw = ChannelSpan(0, 2)))
    }
}

// ===================================================================================================
// Groups, sends, FX
// ===================================================================================================

@Serializable enum class GroupParam { VOLUME, PAN, MUTE, SOLO, REC_ARM, SELECTION, AUTOMATION_MODE, MONITOR, POLARITY, EDIT, COLOR }

@Serializable
data class Group(
    val id: String = newId("grp"),
    val name: String = "",
    val color: Int? = null,
    val active: Boolean = true,
    /** Relative (keeps ratios) vs absolute gain linking. */
    val relative: Boolean = true,
    val params: Set<GroupParam> = setOf(GroupParam.VOLUME, GroupParam.MUTE, GroupParam.SOLO, GroupParam.REC_ARM, GroupParam.SELECTION),
    val leadTrackId: String? = null,
    val extra: Extra = emptyMap(),
)

@Serializable enum class SendKind { AUDIO, MIDI, AUDIO_MIDI }
@Serializable enum class SendPoint { PRE_FX, PRE_FADER, POST_FADER }

/** Send from the owning track. Receives are derived (see [receivesOf]). Target is a track or a hardware output span. */
@Serializable
data class Send(
    val id: String = newId("snd"),
    val targetTrackId: String? = null,
    val hwOut: ChannelSpan? = null,
    val kind: SendKind = SendKind.AUDIO,
    val point: SendPoint = SendPoint.POST_FADER,
    val level: Double = 1.0,
    val pan: Double = 0.0,
    val mute: Boolean = false,
    val phaseInvert: Boolean = false,
    /** Source channel span on this track (null = all) and destination span on the target. */
    val srcChannels: ChannelSpan? = null,
    val dstChannels: ChannelSpan? = null,
    /** MIDI routing: source/dest bus + channel (0 = all). */
    val midiSrcChannel: Int = 0,
    val midiDstChannel: Int = 0,
    /** Feed the target's sidechain input rather than its main input. */
    val sidechain: Boolean = false,
    val extra: Extra = emptyMap(),
)

@Serializable enum class PluginFormat { BUILTIN, CLAP, LV2, VST3, VST2, AU, JSFX, OTHER }
@Serializable enum class FxPosition { INPUT, PRE_FADER, POST_FADER }

@Serializable
data class ParamLink(
    val id: String = newId("lnk"),
    val paramId: String,
    /** Source: another plugin param ("fx:<instanceId>:<paramId>"), track param ("trk:<trackId>:volume"), "midi:cc:<n>", "modulator:<id>". */
    val source: String,
    val scale: Double = 1.0,
    val offset: Double = 0.0,
    val extra: Extra = emptyMap(),
)

@Serializable enum class ModulatorKind { LFO, ENVELOPE_FOLLOWER, MIDI_CC, RANDOM, MACRO }
@Serializable enum class LfoShape { SINE, TRIANGLE, SAW_UP, SAW_DOWN, SQUARE, RANDOM, SAMPLE_HOLD }

@Serializable
data class Modulator(
    val id: String = newId("mod"),
    val kind: ModulatorKind = ModulatorKind.LFO,
    val targetParam: String,
    val shape: LfoShape = LfoShape.SINE,
    val rateHz: Double = 1.0,
    /** If > 0 the rate is tempo-synced: cycle length in quarter notes (overrides [rateHz]). */
    val syncQn: Double = 0.0,
    val depth: Double = 0.5,
    val phase: Double = 0.0,
    val offset: Double = 0.0,
    val enabled: Boolean = true,
    val extra: Extra = emptyMap(),
)

/**
 * Plugin instance. [pluginId] is stable: `sonora.eq8`, `clap:<id>`, `lv2:<uri>`, `vst3:<id>`, `jsfx:<name>`.
 * [stateBase64] is the opaque Processor::saveState blob; [params] holds named param values (param id string -> value)
 * for display/automation when the blob is not available. Chain order = list order within a position.
 */
@Serializable
data class PluginInstance(
    val id: String = newId("fx"),
    val pluginId: String,
    val name: String = "",
    val format: PluginFormat = PluginFormat.BUILTIN,
    val position: FxPosition = FxPosition.POST_FADER,
    val enabled: Boolean = true,
    val bypass: Boolean = false,
    /** Dry/wet 0..1. */
    val wet: Double = 1.0,
    val params: Map<String, Double> = emptyMap(),
    val stateBase64: String? = null,
    val presetName: String? = null,
    /** Track id feeding the sidechain input (null = none). */
    val sidechainSource: String? = null,
    val sidechainChannels: ChannelSpan? = null,
    val links: List<ParamLink> = emptyList(),
    val modulators: List<Modulator> = emptyList(),
    val latencySamples: Int = 0,
    val oversample: Int = 1,
    val uiOpen: Boolean = false,
    val extra: Extra = emptyMap(),
)

@Serializable
data class FxChain(
    val slots: List<PluginInstance> = emptyList(),
    /** Bypass whole chain. */
    val bypass: Boolean = false,
    val extra: Extra = emptyMap(),
) {
    fun at(position: FxPosition) = slots.filter { it.position == position }
}

// ===================================================================================================
// Automation
// ===================================================================================================

@Serializable enum class CurveShape { LINEAR, SQUARE, SLOW, FAST, BEZIER }

/** Automation point. [value] is normalized in the target's natural units (volume: linear gain, pan -1..1, plugin params: their own range). */
@Serializable
data class AutomationPoint(
    val time: Double,
    val value: Double,
    val shape: CurveShape = CurveShape.LINEAR,
    /** Shape of the segment from this point to the next: bezier/slow/fast bend (-1..1). */
    val tension: Double = 0.0,
    val extra: Extra = emptyMap(),
)

/**
 * Automation lane (track or clip envelope). [target] strings:
 * `volume`, `pan`, `panR`, `width`, `trim`, `mute`, `send:<sendId>:level|pan|mute`, `fx:<instanceId>:<paramId>`,
 * `fx:<instanceId>:bypass|wet`, `clip:gain|pan|pitch|rate|mute` (clip envelopes), `tempo`, `midi:cc:<n>`, `midi:pitchbend`.
 */
@Serializable
data class AutomationLane(
    val id: String = newId("aut"),
    val target: String,
    val points: List<AutomationPoint> = emptyList(),
    /** null = follow the track automationMode. */
    val mode: AutomationMode? = null,
    val timeBase: TimeBase = TimeBase.TIME,
    val visible: Boolean = false,
    val armed: Boolean = false,
    val height: Double = 60.0,
    val min: Double = 0.0,
    val max: Double = 1.0,
    val default: Double = 0.0,
    val modulators: List<Modulator> = emptyList(),
    val extra: Extra = emptyMap(),
) {
    /** Value at [t] (same units as point times) using each segment's shape. Empty lane -> [default]. */
    fun valueAt(t: Double): Double {
        if (points.isEmpty()) return default
        if (t <= points.first().time) return points.first().value
        if (t >= points.last().time) return points.last().value
        var lo = 0; var hi = points.size - 1
        while (hi - lo > 1) { val m = (lo + hi) ushr 1; if (points[m].time <= t) lo = m else hi = m }
        val a = points[lo]; val b = points[hi]
        val u = if (b.time == a.time) 1.0 else (t - a.time) / (b.time - a.time)
        val f = when (a.shape) {
            CurveShape.LINEAR -> u
            CurveShape.SQUARE -> 0.0
            CurveShape.SLOW -> u * u * u
            CurveShape.FAST -> 1 - (1 - u) * (1 - u) * (1 - u)
            CurveShape.BEZIER -> u + a.tension.coerceIn(-1.0, 1.0) * u * (1 - u)
        }
        return a.value + (b.value - a.value) * f
    }
}

// ===================================================================================================
// Clips
// ===================================================================================================

@Serializable enum class FadeShape { LINEAR, FAST, SLOW, SMOOTH, SHARP, EQUAL_POWER }

/** Fade in/out. [length] is in seconds. [auto] = auto-crossfade with overlapping neighbour. */
@Serializable
data class Fade(val length: Double = 0.0, val shape: FadeShape = FadeShape.LINEAR, val tension: Double = 0.0, val auto: Boolean = false, val extra: Extra = emptyMap())

@Serializable enum class StretchAlgo { DEFAULT, ELASTIQUE_PRO, ELASTIQUE_EFFICIENT, ELASTIQUE_SOLOIST, RUBBERBAND, BEATS, TONES, TEXTURE, COMPLEX, REPITCH, NONE }
@Serializable enum class SourceKind { AUDIO, MIDI, EMPTY, CLICK, SECTION, VIDEO }
@Serializable enum class ChannelMode { NORMAL, MONO_DOWNMIX, LEFT, RIGHT, SWAP }

/** Maps a source time ([srcPos], seconds in the source) to clip time ([dstPos], seconds from clip start before rate). */
@Serializable
data class StretchMarker(val srcPos: Double, val dstPos: Double, val slope: Double = 0.0, val extra: Extra = emptyMap())

/** What a take plays. AUDIO: [mediaId] -> pool. MIDI: inline [midi] or pooled [midiId]. SECTION: [sectionId] -> Region. */
@Serializable
data class SourceRef(
    val kind: SourceKind = SourceKind.EMPTY,
    val mediaId: String? = null,
    val midiId: String? = null,
    val midi: MidiSource? = null,
    val sectionId: String? = null,
    val extra: Extra = emptyMap(),
)

/**
 * One take of a clip. [startOffset] is in source units: seconds for audio, quarter notes for MIDI.
 * [playRate] 1.0 = original; [pitchSemis] in semitones (fractional = cents); [preservePitch] true = time-stretch.
 */
@Serializable
data class Take(
    val id: String = newId("tke"),
    val name: String = "",
    val source: SourceRef = SourceRef(),
    val startOffset: Double = 0.0,
    val playRate: Double = 1.0,
    val preservePitch: Boolean = true,
    val stretchAlgo: StretchAlgo = StretchAlgo.DEFAULT,
    val pitchSemis: Double = 0.0,
    val reverse: Boolean = false,
    val gain: Double = 1.0,
    val pan: Double = 0.0,
    val phaseInvert: Boolean = false,
    val channelMode: ChannelMode = ChannelMode.NORMAL,
    val stretchMarkers: List<StretchMarker> = emptyList(),
    /** Transient markers in source seconds. */
    val transientMarkers: List<Double> = emptyList(),
    val color: Int? = null,
    val extra: Extra = emptyMap(),
)

/** Timeline item. [position]/[length] in [timeBase] units. Plays [takes][[activeTake]]. */
@Serializable
data class Clip(
    val id: String = newId("clp"),
    val name: String = "",
    val position: Double,
    val length: Double,
    val timeBase: TimeBase = TimeBase.TIME,
    val takes: List<Take> = emptyList(),
    val activeTake: Int = 0,
    val fadeIn: Fade = Fade(),
    val fadeOut: Fade = Fade(),
    val gain: Double = 1.0,
    val locked: Boolean = false,
    val mute: Boolean = false,
    /** Loop the source to fill the clip length. */
    val loopSource: Boolean = false,
    /** Snap offset from clip start, seconds. */
    val snapOffset: Double = 0.0,
    /** Item group id (clips sharing it move/edit together). */
    val groupId: String? = null,
    val color: Int? = null,
    /** Comping lane index (see Track.lanes), -1 = none. */
    val lane: Int = -1,
    /** Clip envelopes (targets `clip:gain`, `clip:pan`, `clip:pitch`...), times in seconds from clip start. */
    val envelopes: List<AutomationLane> = emptyList(),
    /** Per-clip FX chain. */
    val fx: FxChain = FxChain(),
    val extra: Extra = emptyMap(),
) {
    val activeTakeOrNull: Take? get() = takes.getOrNull(activeTake)
    val startOffset: Double get() = activeTakeOrNull?.startOffset ?: 0.0
    val playRate: Double get() = activeTakeOrNull?.playRate ?: 1.0
    val pitchSemis: Double get() = activeTakeOrNull?.pitchSemis ?: 0.0
    val reverse: Boolean get() = activeTakeOrNull?.reverse ?: false
    val source: SourceRef get() = activeTakeOrNull?.source ?: SourceRef()
    val end: Double get() = position + length
}

// ===================================================================================================
// MIDI
// ===================================================================================================

@Serializable enum class NoteExprType { PITCH_BEND, PRESSURE, TIMBRE }

/** MPE / per-note expression point; [offsetQn] relative to note start, [value] -1..1 (pitch bend in semitone-range units of the MPE range) or 0..1. */
@Serializable
data class NoteExpression(val type: NoteExprType, val offsetQn: Double, val value: Double)

/** Note. Times in quarter notes relative to the source (take) start. */
@Serializable
data class MidiNote(
    val id: String = newId("nt"),
    val pitch: Int,
    val velocity: Int = 100,
    val startQn: Double,
    val lengthQn: Double,
    /** 0..15. */
    val channel: Int = 0,
    val muted: Boolean = false,
    val selected: Boolean = false,
    val releaseVelocity: Int = 64,
    val detuneCents: Double = 0.0,
    val expression: List<NoteExpression> = emptyList(),
    val extra: Extra = emptyMap(),
) {
    val endQn: Double get() = startQn + lengthQn
}

@Serializable enum class MidiEventKind { CC, PITCH_BEND, CHANNEL_PRESSURE, POLY_PRESSURE, PROGRAM, SYSEX, TEXT, META, NOTATION }

/**
 * Non-note MIDI event. CC: [data1]=controller, [value]=0..127. PITCH_BEND: [value] -8192..8191.
 * POLY_PRESSURE: [data1]=note. PROGRAM: [value]=program, [data1]=bank (optional). SYSEX: [bytesBase64] (without F0/F7 framing flag; includes data).
 * TEXT/META/NOTATION: [text] (+ [data1] = meta type).
 */
@Serializable
data class MidiEvent(
    val id: String = newId("ev"),
    val kind: MidiEventKind,
    val positionQn: Double,
    val channel: Int = 0,
    val data1: Int = 0,
    val value: Int = 0,
    val bytesBase64: String? = null,
    val text: String? = null,
    val muted: Boolean = false,
    val selected: Boolean = false,
    /** Bezier/curve shape for CC ramps (REAPER CC shapes). */
    val shape: CurveShape = CurveShape.SQUARE,
    val extra: Extra = emptyMap(),
)

/** CC lane displayed in the editor: controller 0..127, or 128 pitch bend, 129 channel pressure, 130 program, 131 sysex, 132 text. */
@Serializable
data class CcLane(val controller: Int, val height: Double = 60.0, val visible: Boolean = true, val extra: Extra = emptyMap())

@Serializable
data class QuantizeSettings(
    val gridQn: Double = 0.25,
    val strength: Double = 1.0,
    val swing: Double = 0.0,
    val quantizeEnd: Boolean = false,
    val rangeQn: Double = 0.0,
    val grooveId: String? = null,
    val extra: Extra = emptyMap(),
)

@Serializable
data class GrooveStep(val positionQn: Double, val offsetQn: Double = 0.0, val velocityScale: Double = 1.0)

@Serializable
data class Groove(val id: String = newId("grv"), val name: String = "", val lengthQn: Double = 4.0, val steps: List<GrooveStep> = emptyList(), val extra: Extra = emptyMap())

@Serializable
data class DrumMapEntry(
    val note: Int, val name: String = "", val outNote: Int = note, val channel: Int = 0,
    val mute: Boolean = false, val solo: Boolean = false, val color: Int? = null, val extra: Extra = emptyMap(),
)

@Serializable
data class DrumMap(val id: String = newId("drm"), val name: String = "", val entries: List<DrumMapEntry> = emptyList(), val extra: Extra = emptyMap())

@Serializable
data class ScaleSettings(val root: Int = 0, val name: String = "major", val highlight: Boolean = true, val snapToScale: Boolean = false)

@Serializable enum class Clef { AUTO, TREBLE, BASS, ALTO, TENOR, PERCUSSION }

/** Basic notation display settings. */
@Serializable
data class NotationSettings(val clef: Clef = Clef.AUTO, val keyFifths: Int = 0, val transposeSemis: Int = 0, val displayQuantizeQn: Double = 0.25, val extra: Extra = emptyMap())

@Serializable
data class MidiSource(
    val id: String = newId("mid"),
    val name: String = "",
    val lengthQn: Double = 4.0,
    val notes: List<MidiNote> = emptyList(),
    val events: List<MidiEvent> = emptyList(),
    val lanes: List<CcLane> = emptyList(),
    val quantize: QuantizeSettings? = null,
    val scale: ScaleSettings? = null,
    val notation: NotationSettings? = null,
    /** PPQ the source was authored at (informational; note times are always QN). */
    val ppq: Int = PPQ,
    val extra: Extra = emptyMap(),
)
```
