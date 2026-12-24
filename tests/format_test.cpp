// Interchange formats: .song, MIDI, DAWproject. Real files: tests/data (see SOURCES.md); everything else is synthetic.
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cmath>
#include <cstdio>
#include "core/engine_bridge.h"
#include "format/common.h"
#include "format/interchange.h"
#include "format/song.h"
#include "format/ubjson.h"
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)
using namespace tram;
using namespace tram::fmt;

static bool near(double a, double b, double eps = 1e-6) { return std::abs(a - b) <= eps; }
template <class F> static bool fails(F f) { try { f(); } catch (const FormatError&) { return true; } return false; }
static const json& item(const json& list, const std::string& name) { static const json none; for (const auto& x : list) if (jstr(x, "name") == name) return x; return none; }
static json& byName(json& list, const std::string& name) { for (auto& x : list) if (jstr(x, "name") == name) return x; throw std::runtime_error("no " + name); }
static void show(const char* what, const QStringList& l) { for (const auto& s : l) std::printf("  %s: %s\n", what, qPrintable(s)); }
static QByteArray repack(const QByteArray& a, const QString& name, const QByteArray& data) { Zip z = Zip::read(a); z.put(name, data); return z.write(); }

// ---- a hand-written session with what ccprobe.song lacks; not made with our writer ----
static QByteArray synthetic() {
  Zip z;
  z.put("metainfo.xml", R"(<?xml version="1.0" encoding="UTF-8"?><MetaInformation><Attribute id="Document:Title" value="Syn &amp; Co"/><Attribute id="Document:Generator" value="Studio One/6"/>
    <Attribute id="Media:SampleRate" value="48000"/><Attribute id="Media:Artist" value="Nobody&nbsp;X"/></MetaInformation>)");
  z.put("Song/song.xml", QByteArray("\xEF\xBB\xBF") + R"(<?xml version="1.0" encoding="UTF-8"?>
<Song><Attributes x:id="Root" length="100" futureThing="keep me">
 <Attributes x:id="timeContext" sampleRate="48000">
  <TempoMap x:id="tempoMap"><Attributes x:id="envelope"><EnvelopePoint value="0.28"/></Attributes>
   <TempoMapSegment curveType="0" start="0" end="8" tempo="0.5"/><TempoMapSegment curveType="0" start="8" end="1000000" tempo="1"/><TempoMapSegment curveType="0" start="1000000" end="1.7e+200" tempo="0.5"/></TempoMap>
  <TimeSignatureMap x:id="timeSignatureMap"><TimeSignatureMapSegment start="0" numerator="4" denominator="4"/><TimeSignatureMapSegment start="8" numerator="3" denominator="4"/></TimeSignatureMap>
  <KeySignatureMap x:id="keySignatureMap"><Attributes root="1" scale="minor" start="0" anchor="1"/></KeySignatureMap>
 </Attributes>
 <List x:id="Tracks">
  <MarkerTrack><MarkerEvent markerType="2" name="Start"/><MarkerEvent markerType="3" start="64" name="End"/><MarkerEvent markerType="0" start="4" name="Verse"/></MarkerTrack>
  <ArrangerTrack><ArrangerEvent name="Intro" start="0" length="8" color="FF0000FF"/><ArrangerEvent name="Pad" start="1000004" length="8"/></ArrangerTrack>
  <ChordTrack><ChordEvent start="4" length="4"><Attributes x:id="chord" root="3" intervals="FF 0 0 FF 0 0 0 FF 0 0 FF 0" type="1"/></ChordEvent></ChordTrack>
  <FolderTrack trackID="{F0}" name="Band"><Attributes x:id="attributes" expanded="1"/></FolderTrack>
  <MediaTrack mediaType="Audio" trackID="{A1}" name="Vox" parentFolder="{F0}" color="FF112233" mystery="42"><UID x:id="channelID" uid="{CA1}"/>
   <Attributes x:id="AutomationRegionList"><AutomationRegion title="Volume" identity="param:///AudioMixer/{CA1}/volume"><Url x:id="points" type="1" url="media:///Envelopes/Vox/Volume.envelopex"/></AutomationRegion></Attributes>
   <List x:id="Events">
    <AudioEvent start="8" timeFormat="0" length="2" offset="0.5" speed="1.25" transpose="2" tune="-50" clipID="{MA}" name="take" mute="1"><Attributes x:id="volumeCurve" level="0.5" fadeIn.length="0.1" fadeOut.length="0.2"/></AudioEvent>
    <AudioEvent start="2" timeFormat="2" length="4" offset="1" clipID="{MA}" name="beats"/>
    <AudioEvent start="1000008" timeFormat="2" length="4" clipID="{MA}" name="scratch"/>
    <AudioEvent start="40" timeFormat="0" length="1" clipID="{GONE}" name="lost"/>
   </List></MediaTrack>
  <MediaTrack mediaType="Music" trackID="{M1}" name="Keys"><UID x:id="channelID" uid="{CM1}"/>
   <List x:id="Layers" activeLayer="1"><Attributes id="0" layerName="One"><List x:id="Events"><MusicPart start="0" length="4" clipID="{PA}" name="p1"/></List></Attributes>
    <Attributes id="1" layerName="Two"><List x:id="Events"><MusicPart start="4" length="4" offset="1" transpose="12" clipID="{PA}" name="p2"/></List></Attributes></List></MediaTrack>
  <MediaTrack mediaType="Music" trackID="{M2}" name="Keys 2"><UID x:id="channelID" uid="{CM2}"/></MediaTrack>
  <VideoTrack trackID="{V}"/>
 </List></Attributes></Song>)");
  z.put("Song/mediapool.xml", R"(<MediaPool><Attributes x:id="rootFolder"><MediaFolder name="Audio"><AudioClip mediaID="{MA}" useCount="3"><Url x:id="path" type="1" url="file:///C:/Old Place/Song/Media/v%20ox.wav"/>
    <Attributes x:id="format" frameCount="96000" sampleRate="48000" numChannels="1" bitDepth="24"/></AudioClip></MediaFolder>
    <MediaFolder name="Music"><MusicClip mediaID="{PA}" name="p1" useCount="2"><Url x:id="dataPath" url="media:///Performances/Keys/p1.musicx"/></MusicClip></MediaFolder></Attributes>
    <Attributes x:id="documentPath" url="file:///C:/Old Place/Song/x.song"/></MediaPool>)");
  z.put("Devices/audiomixer.xml", R"x(<AudioMixer><Attributes x:id="channels"><ChannelGroup name="AudioOutput"><AudioOutputChannel label="Main" gain="0.9" pan="0.5"><UID x:id="uniqueID" uid="{OUT}"/></AudioOutputChannel></ChannelGroup>
   <ChannelGroup name="AudioTrack"><AudioTrackChannel label="Vox" gain="0.5" pan="0.75" mute="1" solo="1"><UID x:id="uniqueID" uid="{CA1}"/><Attributes x:id="Automation" mode="1"/>
     <Attributes x:id="Inserts"><Attributes name="FX01" bypass="1"><UID x:id="deviceClassID" uid="{C}"/><Attributes x:id="deviceData" name="Comp"><UID x:id="uniqueID" uid="{D1}"/></Attributes>
       <Attributes x:id="ghostData"><Attributes x:id="classInfo" classID="{00112233-4455-6677-8899-AABBCCDDEEFF}" name="Comp" subCategory="VST3/Dynamics"/></Attributes><String x:id="presetPath" text="Presets/Channels/Vox/1 - Comp.vstpreset"/></Attributes>
      <Attributes name="FX02"><Attributes x:id="deviceData" name="Native"><UID x:id="uniqueID" uid="{D2}"/></Attributes><Attributes x:id="ghostData"><Attributes x:id="classInfo" classID="{N}" name="Native" subCategory="(Native)"/></Attributes></Attributes>
      <Attributes x:id="Presets"/></Attributes>
     <Attributes x:id="InputFX" gain="6" invertPhaseL="1" invertPhaseR="0"/>
     <Attributes x:id="Sends"><Attributes name="Send01" prefader="1" level="0.25" pan="0"><Connection x:id="destination" objectID="{FX}/Input" friendlyName="Verb"/></Attributes></Attributes>
     <Attributes x:id="VCATarget"><Connection x:id="vcaTarget" objectID="{VCA}/Output"/></Attributes>
     <Connection x:id="destination" objectID="{BUS}/Input" friendlyName="Group"/></AudioTrackChannel></ChannelGroup>
   <ChannelGroup name="AudioSynth"><AudioSynthChannel label="Keys" gain="0.7" pan="0.5"><UID x:id="uniqueID" uid="{SY}"/><Connection x:id="destination" objectID="{OUT}/Input"/></AudioSynthChannel></ChannelGroup>
   <ChannelGroup name="AudioGroup"><AudioGroupChannel label="Group" gain="1" pan="0.5"><UID x:id="uniqueID" uid="{BUS}"/><Connection x:id="destination" objectID="{OUT}/Input"/></AudioGroupChannel></ChannelGroup>
   <ChannelGroup name="AudioEffect"><AudioEffectChannel label="Verb" gain="1" pan="0.5"><UID x:id="uniqueID" uid="{FX}"/></AudioEffectChannel></ChannelGroup>
   <ChannelGroup name="AudioVCA"><AudioVCAChannel label="All" gain="1"><UID x:id="uniqueID" uid="{VCA}"/></AudioVCAChannel></ChannelGroup></Attributes></AudioMixer>)x");
  z.put("Devices/musictrackdevice.xml", R"(<MusicTrackDevice><Attributes x:id="channels"><ChannelGroup name="MusicTrack">
    <MusicTrackChannel label="Keys"><UID x:id="uniqueID" uid="{CM1}"/><Connection x:id="instrumentOut" objectID="{SY}/Input"/><Connection x:id="destination" objectID="{INST}/MusicInput00"/></MusicTrackChannel>
    <MusicTrackChannel label="Keys 2"><UID x:id="uniqueID" uid="{CM2}"/><Connection x:id="instrumentOut" objectID="{SY}/Input"/><Connection x:id="destination" objectID="{INST}/MusicInput00"/></MusicTrackChannel></ChannelGroup></Attributes></MusicTrackDevice>)");
  z.put("Devices/audiosynthfolder.xml", R"(<AudioSynthFolder><Attributes name="Inst01"><Attributes x:id="deviceData" name="Piano"><UID x:id="uniqueID" uid="{INST}"/></Attributes>
    <Attributes x:id="ghostData"><Attributes x:id="classInfo" classID="{0F0E0D0C-0B0A-0908-0706-050403020100}" name="Piano" subCategory="VST3/Instrument"/></Attributes><String x:id="presetPath" text="Presets/Synths/1 - Piano.vstpreset"/></Attributes></AudioSynthFolder>)");
  const QByteArray preset = "VST3" + QByteArray("\1\0\0\0", 4) + "00112233445566778899AABBCCDDEEFF" + QByteArray(8, '\0') + "opaque";
  z.put("Presets/Channels/Vox/1 - Comp.vstpreset", preset);
  z.put("Presets/Synths/1 - Piano.vstpreset", QByteArray(preset).replace("00112233445566778899AABBCCDDEEFF", "0F0E0D0C0B0A09080706050403020100"));
  z.put("Vendor/unknown.bin", QByteArray("\0\1\2future", 9));
  Ubj perf = Ubj::object(), notes = Ubj::array(), env = Ubj::object();
  perf.set("timeFormat", Ubj::integer(2));
  for (int i = 0; i < 3; ++i) {
    Ubj n = Ubj::object();
    n.set("pitch", Ubj::integer(60 + i)); n.set("noteId", Ubj::integer(i + 1)); n.set("velocity", Ubj::real(0.5)); n.set("length", Ubj::real(1)); n.set("future", Ubj::string("kept"));
    if (i) n.set("start", Ubj::real(i));
    notes.push(n);
  }
  perf.set("events", notes);
  z.put("Performances/Keys/p1.musicx", perf.encode());
  Ubj ev = Ubj::array();
  for (double q : {0.0, 4.0}) { Ubj p = Ubj::object(); if (q) p.set("start", Ubj::real(q)); p.set("value", Ubj::real(q ? 0.3162355422973633 : 0)); ev.push(p); }
  env.set("events", ev);
  z.put("Envelopes/Vox/Volume.envelopex", env.encode());
  return z.write();
}

static int testUbjson() {
  const Zip z = Zip::read(readFile(TEST_DATA "/ccprobe.song"));
  const QByteArray* real = z.find("Performances/ccprobe CH1/ccprobe CH1(0).musicx");
  CHECK(real && real->size() == 1059);
  CHECK(Ubj::parse(*real).encode() == *real);
  // every marker, odd length types, optimized containers, no-ops
  static const char lit[] = "{" "i\1a" "[ZTFNi\xFFU\xFFI\x80\0l\0\1\0\0L\0\0\0\0\0\0\0\1" "d\x3F\x80\0\0D\x3F\xF0\0\0\0\0\0\0C\x41" "SI\0\2hi" "HU\1" "7" "]"
    "U\1b[$U#i\3\1\2\3" "NI\0\1c{#U\1i\1x[$Z#i\2" "i\1d{$i#i\1i\1y\5" "}";
  const QByteArray all(lit, sizeof lit - 1);
  CHECK(Ubj::parse(all).encode() == all);
  CHECK(Ubj::parse(all).get("d")->num("y", 0) == 5 && Ubj::parse(all).get("a")->items.size() == 14);
  for (qsizetype n = 0; n < real->size(); ++n) CHECK(fails([&] { Ubj::parse(real->left(n)); }));
  CHECK(fails([] { Ubj::parse(QByteArray(100000, '[')); }));
  CHECK(fails([] { Ubj::parse("[$Z#L" + QByteArray("\x7F\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 8)); }));  // a "bomb" of free values
  CHECK(fails([] { Ubj::parse("Si\xFFx"); }));
  return 0;
}

static int testArchives() {
  const QByteArray good = readFile(TEST_DATA "/ccprobe.song");
  auto rejects = [&](const QByteArray& a) { return fails([&] { parseSong(a, {}); }) && fails([&] { parseDawproject(a, {}, {}); }); };
  CHECK(rejects({}) && rejects("PK") && rejects("hello") && rejects(good.left(good.size() / 2)) && rejects(good.mid(100)));
  for (const char* n : {"../evil", "/abs", "a/../../b", "C:/x", "..\\x", "\\x"}) {
    CHECK(!safeEntryName(n));
    Zip z;
    z.put(QString(qstrlen(n), 'q'), "x");
    CHECK(rejects(z.write().replace(QByteArray(qstrlen(n), 'q'), n)));
  }
  { Zip z; z.entries = {{"a", "1"}, {"a", "2"}}; CHECK(rejects(z.write())); }
  { QByteArray b = good; const auto cd = b.indexOf("PK\1\2"); b[cd + 8] = 1; CHECK(rejects(b)); }                       // encrypted
  { QByteArray b = good; const auto cd = b.indexOf("PK\1\2"); for (int i = 24; i < 28; ++i) b[cd + i] = '\x7F'; CHECK(rejects(b)); }  // claims 2 GB
  { QByteArray b = good; const auto e = b.indexOf("PK\5\6"); b[e + 8] = b[e + 10] = '\xF0'; b[e + 9] = b[e + 11] = '\x7F'; CHECK(rejects(b)); }  // claims 32752 entries
  // damage anywhere must end in an error or a readable result, never a crash
  int threw = 0;
  quint32 r = 1;
  for (int i = 0; i < 300; ++i) {
    QByteArray b = good;
    for (int k = 0; k < 3; ++k) { r = r * 1103515245 + 12345; b[(r >> 8) % b.size()] = char(r >> 3); }
    threw += fails([&] { parseSong(b, {}); });
  }
  CHECK(threw > 200);
  // damage inside valid archives
  const QByteArray syn = synthetic();
  const Zip whole = Zip::read(syn);
  for (const auto& e : whole.entries) for (int i = 0; i < 25; ++i) {
    QByteArray d = e.data;
    for (int k = 0; k < 4 && !d.isEmpty(); ++k) { r = r * 1103515245 + 12345; d[(r >> 8) % d.size()] = "0<\"9-/x>"[(r >> 3) & 7]; }
    const QByteArray a = repack(syn, e.name, d);
    try { const SongImport s = parseSong(a, {}); writeSong(s.project, a); } catch (const FormatError&) {}
  }
  CHECK(fails([&] { parseSong(repack(good, "Song/song.xml", "<!DOCTYPE a [<!ENTITY b \"c\">]><Song>&b;</Song>"), {}); }));
  CHECK(fails([&] { parseSong(repack(good, "Song/song.xml", QByteArray("<a>").repeated(5000)), {}); }));
  // absent parts are tolerated
  for (const auto& gone : whole.entries) if (gone.name != "Song/song.xml") {
    Zip z = Zip::read(syn);
    std::erase_if(z.entries, [&](const ZipEntry& e) { return e.name == gone.name; });
    const SongImport s = parseSong(z.write(), {});
    CHECK(s.project["tracks"].size() >= 4);
  }
  return 0;
}

static int testRealSong() {
  const SongImport s = readSong(TEST_DATA "/ccprobe.song");
  const json& p = s.project;
  show("ccprobe", s.warnings);
  CHECK(p["name"] == "ccprobe" && p["sampleRate"] == 44100 && p["bitDepth"] == 24);
  CHECK(p["tempoMap"]["tempi"].size() == 1 && p["tempoMap"]["tempi"][0]["bpm"] == 120.0);
  CHECK(p["tempoMap"]["timeSigs"] == json::parse(R"([{"bar":0,"num":4,"den":4}])"));
  CHECK(p["keyEvents"].empty() && p["markers"].empty() && p["regions"].empty() && p["extra"]["song"]["endQn"] == 600.0);
  CHECK(p["master"]["name"] == "2TrackIn" && p["master"]["volume"] == 1.0 && p["master"]["pan"] == 0.0);
  CHECK(p["tracks"].size() == 1);
  const json& t = p["tracks"][0];
  CHECK(t["name"] == "ccprobe CH1" && t["kind"] == "INSTRUMENT" && t["recArm"] == true && t["clips"].size() == 1);
  CHECK(quint32(t["color"].get<qint64>()) == 0xFF0561DDu);
  const json &c = t["clips"][0], &m = c["takes"][0]["source"]["midi"];
  CHECK(c["position"] == 0.0 && c["length"] == 4.0 && c["timeBase"] == "BEATS");
  CHECK(m["notes"].size() == 1 && m["notes"][0]["pitch"] == 60 && m["notes"][0]["velocity"] == 100 && m["notes"][0]["startQn"] == 0.0 && m["notes"][0]["lengthQn"] == 4.0);
  int cc1 = 0, cc11 = 0, bend = 0, last = -1, top = 0;
  for (const auto& e : m["events"]) {
    if (e["kind"] == "CC" && e["data1"] == 1) { ++cc1; last = e["value"]; }
    if (e["kind"] == "CC" && e["data1"] == 11) ++cc11;
    if (e["kind"] == "PITCH_BEND") { ++bend; top = std::max(top, e["value"].get<int>()); }
  }
  CHECK(cc1 == 7 && last == 127 && cc11 == 3 && bend == 8 && top == 8191);
  CHECK(p["loop"]["end"] == 2.0 && p["loop"]["enabled"] == false && p["metadata"]["artist"] == "Adam Morgan");

  // nothing changed: every entry keeps its bytes, none are added
  const QByteArray raw = readFile(TEST_DATA "/ccprobe.song");
  const SongExport same = writeSong(p, raw);
  show("ccprobe unchanged", same.warnings);
  CHECK(same.warnings.isEmpty());
  const Zip a = Zip::read(raw), b = Zip::read(same.archive);
  CHECK(a.entries.size() == b.entries.size());
  for (size_t i = 0; i < a.entries.size(); ++i) CHECK(a.entries[i].name == b.entries[i].name && a.entries[i].data == b.entries[i].data && a.entries[i].method == b.entries[i].method);

  // one note edited: only the performance changes, and in it only that note
  json q = p;
  json& note = q["tracks"][0]["clips"][0]["takes"][0]["source"]["midi"]["notes"][0];
  note["pitch"] = 64;
  const SongExport one = writeSong(q, raw);
  int changed = 0;
  const Zip o = Zip::read(one.archive);
  CHECK(o.entries.size() == a.entries.size());
  for (const auto& e : a.entries) if (*o.find(e.name) != e.data) { ++changed; CHECK(e.name.endsWith(".musicx") && o.find(e.name)->size() == e.data.size()); }
  CHECK(changed == 1 && one.warnings.isEmpty());
  CHECK(parseSong(one.archive, {}).project["tracks"][0]["clips"][0]["takes"][0]["source"]["midi"]["notes"][0]["pitch"] == 64);
  return 0;
}

static int testSyntheticSong() {
  QTemporaryDir dir;
  QDir(dir.path()).mkpath("Media");
  { QFile f(dir.path() + "/Media/v ox.wav"); CHECK(f.open(QIODevice::WriteOnly)); }  // found by name although the stored path is foreign
  const QByteArray raw = synthetic();
  const SongImport s = parseSong(raw, dir.path() + "/x.song");
  const json& p = s.project;
  show("synthetic", s.warnings);
  CHECK(p["name"] == "Syn & Co" && p["tempoMap"]["tempi"].size() == 2 && p["tempoMap"]["tempi"][1]["bpm"] == 60.0);
  CHECK(p["tempoMap"]["timeSigs"][1] == json::parse(R"({"bar":2,"num":3,"den":4})"));
  CHECK(p["keyEvents"][0]["root"] == 4 && p["keyEvents"][0]["scale"] == "minor");  // one sharp, minor = E minor
  CHECK(p["markers"].size() == 1 && p["markers"][0]["name"] == "Verse" && p["markers"][0]["position"] == 4.0);
  CHECK(p["regions"].size() == 1 && p["regions"][0]["end"] == 8.0 && quint32(p["regions"][0]["color"].get<qint64>()) == 0xFFFF0000u);
  CHECK(p["chords"][0]["root"] == 9 && p["chords"][0]["text"] == "Am7");
  const json &v = item(p["tracks"], "Vox"), &k = item(p["tracks"], "Keys"), &k2 = item(p["tracks"], "Keys 2");
  const std::string folder = item(p["tracks"], "Band")["id"], bus = item(p["tracks"], "Group")["id"], fx = item(p["tracks"], "Verb")["id"], vca = item(p["tracks"], "All")["id"];
  CHECK(v["parentId"] == folder && v["volume"] == 0.5 && v["pan"] == -0.5 && v["mute"] == true && v["solo"] == true && v["output"]["targetTrackId"] == bus && v["vcaIds"][0] == vca);
  CHECK(near(v["trim"], 1.99526, 1e-4) && v["phaseMask"] == 1 && item(p["tracks"], "Verb")["kind"] == "AUX" && item(p["tracks"], "All")["kind"] == "VCA");
  CHECK(v["sends"].size() == 1 && v["sends"][0]["targetTrackId"] == fx && v["sends"][0]["level"] == 0.25 && v["sends"][0]["point"] == "PRE_FADER" && v["sends"][0]["pan"] == 1.0);
  const json& slots_ = v["fx"]["slots"];
  CHECK(slots_.size() == 2 && slots_[0]["pluginId"] == "vst3:00112233445566778899AABBCCDDEEFF" && slots_[0]["bypass"] == true && slots_[0].contains("stateBase64") && slots_[1]["format"] == "OTHER");
  CHECK(v["automation"][0]["target"] == "volume" && near(v["automation"][0]["points"][1]["value"], 1) && v["automation"][0]["points"][1]["time"] == 4.0);
  CHECK(v["clips"].size() == 3);
  const json &c = item(v["clips"], "take"), &tk = c["takes"][0];  // at beat 8 the tempo is 60: 2 s = 2 beats
  CHECK(c["position"] == 8.0 && near(c["length"], 2) && tk["startOffset"] == 0.5 && tk["playRate"] == 1.25 && tk["pitchSemis"] == 1.5 && c["gain"] == 0.5 && c["mute"] == true);
  CHECK(near(c["fadeIn"]["length"], 0.1) && near(c["fadeOut"]["length"], 0.2));
  CHECK(near(item(v["clips"], "beats")["takes"][0]["startOffset"], 0.5));  // one beat at 120 BPM
  CHECK(p["pool"]["sources"][0]["path"] == (dir.path() + "/Media/v ox.wav").toStdString() && !p["pool"]["sources"][0].contains("extra"));
  CHECK(k["fx"]["slots"][0]["pluginId"] == "vst3:0F0E0D0C0B0A09080706050403020100" && k["volume"] == 0.7 && k["lanes"].size() == 2 && k["lanes"][0]["muted"] == true && k["lanes"][1]["muted"] == false);
  CHECK(k["clips"][1]["lane"] == 1 && k["clips"][1]["takes"][0]["startOffset"] == 1.0 && k["clips"][1]["takes"][0]["pitchSemis"] == 12.0);
  CHECK(p["midiPool"].size() == 1 && k["clips"][0]["takes"][0]["source"]["midiId"] == p["midiPool"][0]["id"] && p["midiPool"][0]["notes"].size() == 3);
  CHECK(k2["kind"] == "MIDI" && k2["sends"][0]["kind"] == "MIDI" && k2["sends"][0]["targetTrackId"] == k["id"]);
  const json& scr = p["extra"]["song"]["scratch"];
  CHECK(scr["clips"].size() == 1 && scr["regions"].size() == 1 && scr["tempi"].size() == 1);
  for (const char* w : {"VideoTrack", "future", "Vendor", "Native", "not in the media pool"}) CHECK(s.warnings.join('\n').contains(w));

  const SongExport same = writeSong(p, raw);
  show("synthetic unchanged", same.warnings);
  const Zip a = Zip::read(raw), b = Zip::read(same.archive);
  CHECK(a.entries.size() == b.entries.size());
  for (const auto& e : a.entries) CHECK(*b.find(e.name) == e.data);

  // edit nearly everything, save, read again
  json q = p;
  json &qv = byName(q["tracks"], "Vox"), &qk = byName(q["tracks"], "Keys");
  qv["name"] = "Lead"; qv["volume"] = 0.8; qv["pan"] = 0.25; qv["mute"] = false; qv["color"] = qint32(0xFF102030); qv["output"] = {{"kind", "MASTER"}};
  qv["fx"]["slots"].erase(1);
  qv["sends"][0]["level"] = 0.6;
  qv["automation"][0]["points"].push_back({{"time", 6.0}, {"value", 0.5}});
  byName(qv["clips"], "take")["position"] = 10.0;
  byName(qv["clips"], "take").erase("fadeIn");
  for (auto it = qv["clips"].begin(); it != qv["clips"].end(); ++it) if ((*it)["name"] == "lost") { qv["clips"].erase(it); break; }
  q["midiPool"][0]["notes"].erase(1);
  q["midiPool"][0]["notes"].push_back({{"id", "new"}, {"pitch", 72}, {"velocity", 90}, {"startQn", 0.5}, {"lengthQn", 0.25}});
  q["midiPool"][0]["events"].push_back({{"id", "e1"}, {"kind", "CC"}, {"data1", 7}, {"value", 100}, {"positionQn", 0.0}});
  q["midiPool"][0]["events"].push_back({{"id", "e2"}, {"kind", "CC"}, {"data1", 7}, {"value", 20}, {"positionQn", 2.0}});
  q["markers"].push_back({{"id", "mk"}, {"name", "Here"}, {"position", 5.0}, {"timeBase", "TIME"}});  // 5 s = beat 9
  q["regions"].clear();
  q["tempoMap"]["tempi"][1]["bpm"] = 90.0;
  json nt = json::parse(R"({"id":"t-new","name":"New","kind":"AUDIO","volume":1.0,"pan":-1.0,"parentId":"","clips":[],"sends":[{"id":"s-new","targetTrackId":"","level":0.5}]})");
  nt["sends"][0]["targetTrackId"] = fx;
  json moved = byName(qv["clips"], "beats");
  for (auto it = qv["clips"].begin(); it != qv["clips"].end(); ++it) if ((*it)["name"] == "beats") { qv["clips"].erase(it); break; }
  nt["clips"].push_back(moved);
  q["tracks"].insert(q["tracks"].begin(), nt);
  for (auto it = q["tracks"].begin(); it != q["tracks"].end(); ++it) if ((*it)["name"] == "Keys 2") { q["tracks"].erase(it); break; }
  (void)qk;
  const SongExport e = writeSong(q, raw);
  show("synthetic edited", e.warnings);
  const json g = parseSong(e.archive, dir.path() + "/x.song").project;
  const json &gv = item(g["tracks"], "Lead"), &gn = item(g["tracks"], "New");
  CHECK(g["tracks"][0]["id"] == "t-new" && gn["pan"] == -1.0 && gn["sends"][0]["id"] == "s-new" && gn["sends"][0]["targetTrackId"] == fx && gn["output"]["kind"] == "MASTER");
  CHECK(gn["clips"].size() == 1 && gn["clips"][0]["id"] == moved["id"] && near(gn["clips"][0]["position"], 2));
  CHECK(gv["id"] == v["id"] && gv["volume"] == 0.8 && near(gv["pan"], 0.25) && !gv.contains("mute") && quint32(gv["color"].get<qint64>()) == 0xFF102030u && gv["output"]["kind"] == "MASTER");
  CHECK(gv["fx"]["slots"].size() == 1 && gv["fx"]["slots"][0] == slots_[0] && near(gv["sends"][0]["level"], 0.6) && gv["automation"][0]["points"].size() == 3 && near(gv["automation"][0]["points"][2]["value"], 0.5));
  CHECK(gv["clips"].size() == 1 && gv["clips"][0]["id"] == c["id"] && near(gv["clips"][0]["position"], 10) && near(gv["clips"][0]["length"], 2) && !gv["clips"][0].contains("fadeIn"));
  CHECK(g["midiPool"][0]["notes"].size() == 3 && g["midiPool"][0]["events"].size() == 3);  // a step is stored as two points
  CHECK(g["markers"].size() == 2 && near(g["markers"][1]["position"], 9.5) && g["markers"][1]["id"] == "mk" && g["regions"].empty() && g["tempoMap"]["tempi"][1]["bpm"] == 90.0);
  CHECK(item(g["tracks"], "Keys 2").is_null() && g["extra"]["song"]["scratch"] == scr);
  const Zip ez = Zip::read(e.archive);
  CHECK(*ez.find("Vendor/unknown.bin") == *a.find("Vendor/unknown.bin"));
  CHECK(ez.find("Song/song.xml")->contains("futureThing=\"keep me\"") && ez.find("Song/song.xml")->contains("mystery=\"42\"") && ez.find("Song/song.xml")->contains("VideoTrack"));
  int kept = 0;
  const Ubj played = Ubj::parse(*ez.find("Performances/Keys/p1.musicx"));
  for (const auto& n : played.get("events")->items) kept += n.value.get("future") != nullptr;
  CHECK(kept == 2);  // unknown note data survives on the untouched notes
  // a second save of the re-read project changes nothing
  const json g2 = parseSong(e.archive, dir.path() + "/x.song").project;
  const Zip z1 = Zip::read(writeSong(g2, e.archive).archive);
  CHECK(z1.entries.size() == ez.entries.size());
  for (const auto& x : ez.entries) CHECK(*z1.find(x.name) == x.data);
  // someone else's archive: nothing may be deleted from it
  json f = q;
  f["extra"]["song"]["sha256"] = "0";
  CHECK(!item(parseSong(writeSong(f, raw).archive, {}).project["tracks"], "Keys 2").is_null());
  return 0;
}

static json full() {
  json p = json::parse(R"({"schemaVersion":1,"name":"Tèst <1> 𝄞","sampleRate":48000,"bitDepth":32,"notes":"línia\nsegona","metadata":{"artist":"Me & \"you\""},
   "tempoMap":{"tempi":[{"qn":0.0,"bpm":100.0,"shape":"STEP"},{"qn":16.0,"bpm":140.0}],"timeSigs":[{"bar":0,"num":3,"den":4},{"bar":4,"num":6,"den":8}]},
   "master":{"id":"master","name":"Main","kind":"MASTER","volume":0.9},
   "markers":[{"id":"m1","name":"A","position":3.0,"timeBase":"BEATS"}],
   "regions":[{"id":"r1","name":"Verse","start":0.0,"end":12.0,"timeBase":"BEATS","kind":"SECTION"}],
   "chords":[{"id":"c1","position":0.0,"root":2,"quality":"m7"}],
   "keyEvents":[{"position":0.0,"root":2,"scale":"major"}],
   "pool":{"sources":[{"id":"s1","name":"a.wav","path":"/nowhere/a b.wav","sampleRate":48000,"channels":2,"lengthFrames":480000,"bitDepth":24}]},
   "tracks":[
    {"id":"f","name":"Folder","kind":"FOLDER"},
    {"id":"a","name":"Audio","kind":"AUDIO","parentId":"f","volume":0.5,"pan":0.5,"color":-16711936,"sends":[{"id":"sn","targetTrackId":"x","level":0.3,"point":"PRE_FADER"}],"output":{"kind":"TRACK","targetTrackId":"b"},
     "automation":[{"id":"au","target":"volume","timeBase":"BEATS","points":[{"time":0.0,"value":1.0},{"time":4.0,"value":0.25}]}],
     "clips":[{"id":"ca","name":"clip","position":1.2,"length":2.5,"timeBase":"TIME","gain":0.5,"fadeIn":{"length":0.25},"takes":[{"id":"ta","startOffset":0.75,"playRate":1.5,"source":{"kind":"AUDIO","mediaId":"s1"}}]}]},
    {"id":"i","name":"Synth","kind":"INSTRUMENT","volume":0.6,"fx":{"slots":[{"id":"v","name":"Vst","pluginId":"vst3:00112233445566778899AABBCCDDEEFF","format":"VST3"},{"id":"w","name":"Fx","pluginId":"vst3:FF112233445566778899AABBCCDDEEFF","format":"VST3","bypass":true}]},
     "clips":[{"id":"cm","name":"riff","position":3.0,"length":6.0,"timeBase":"BEATS","takes":[{"id":"tm","source":{"kind":"MIDI","midi":{"id":"mm","lengthQn":6.0,
      "notes":[{"id":"n1","pitch":60,"velocity":100,"startQn":0.0,"lengthQn":1.0},{"id":"n2","pitch":64,"velocity":1,"startQn":1.3333333333,"lengthQn":0.5},{"id":"n3","pitch":67,"velocity":127,"startQn":2.0,"lengthQn":4.0}],
      "events":[{"id":"e1","kind":"PITCH_BEND","positionQn":0.0,"value":-8192,"shape":"LINEAR"},{"id":"e2","kind":"PITCH_BEND","positionQn":2.0,"value":8191,"shape":"LINEAR"},{"id":"e3","kind":"CC","data1":74,"positionQn":1.0,"value":33,"shape":"LINEAR"}]}}}]}]},
    {"id":"b","name":"Bus","kind":"BUS","volume":0.7},
    {"id":"x","name":"Verb","kind":"AUX","volume":1.0}]})");
  QByteArray st = "PST1" + QByteArray("\3\0\0\0abc\2\0\0\0de", 13);
  p["tracks"][2]["fx"]["slots"][0]["stateBase64"] = st.toBase64().toStdString();
  return p;
}

static int testFromScratch() {
  const json p = full();
  const SongExport e = writeSong(p);
  show("from scratch", e.warnings);
  CHECK(e.warnings.isEmpty());
  const json g = parseSong(e.archive, {}).project;
  CHECK(g["name"] == p["name"] && g["notes"] == p["notes"] && g["metadata"] == p["metadata"] && g["bitDepth"] == 32 && g["tempoMap"]["timeSigs"] == p["tempoMap"]["timeSigs"]);
  CHECK(g["tempoMap"]["tempi"].size() == 2 && g["tempoMap"]["tempi"][1]["bpm"] == 140.0 && g["keyEvents"][0]["root"] == 2 && g["chords"][0]["text"] == "Dm7");
  const json &a = item(g["tracks"], "Audio"), &i = item(g["tracks"], "Synth");
  CHECK(a["id"] == "a" && a["parentId"] == "f" && a["output"]["targetTrackId"] == "b" && near(a["pan"], 0.5) && a["color"] == -16711936 && a["sends"][0]["targetTrackId"] == "x");
  CHECK(near(a["clips"][0]["position"], 2) && near(a["clips"][0]["length"], 2.5 * 100 / 60) && a["clips"][0]["takes"][0]["startOffset"] == 0.75 && near(a["automation"][0]["points"][1]["value"], 0.25));
  CHECK(i["fx"]["slots"].size() == 2 && i["fx"]["slots"][0]["extra"]["song"]["instrument"] == true && i["fx"]["slots"][1]["bypass"] == true && i["volume"] == 0.6);
  const QByteArray st = QByteArray::fromBase64(QByteArray::fromStdString(i["fx"]["slots"][0]["stateBase64"]));
  CHECK(st.startsWith("VST3") && st.mid(48, 5) == "abcde" && st.mid(53, 4) == "List");
  const json& m = i["clips"][0]["takes"][0]["source"]["midi"];
  CHECK(m["notes"].size() == 3 && m["notes"][1]["velocity"] == 1 && near(m["notes"][1]["startQn"], 1.3333333333, 1e-9) && m["events"].size() == 3);

  // on disk: save, save again, move, foreign change
  QTemporaryDir dir;
  const QString f1 = dir.path() + "/one.song", f2 = dir.path() + "/two.song";
  json q = p;
  SongSaved s = saveSong(q, f1);
  q["extra"]["song"] = s.link;
  q["tracks"][1]["volume"] = 0.123;
  s = saveSong(q, f1);
  q["extra"]["song"] = s.link;
  CHECK(item(readSong(f1).project["tracks"], "Audio")["volume"] == 0.123 && !QFile::exists(dir.path() + "/one.before-openstudio.song"));
  s = saveSong(q, f2);
  CHECK(item(readSong(f2).project["tracks"], "Audio")["volume"] == 0.123);
  { QFile f(f1); CHECK(f.open(QIODevice::Append)); f.write("x"); }
  const QByteArray before = readFile(f1);
  CHECK(fails([&] { saveSong(q, f1); }) && readFile(f1) == before);
  // a session from the other program keeps a copy
  const QString c = dir.path() + "/cc.song";
  CHECK(QFile::copy(TEST_DATA "/ccprobe.song", c));
  json r = readSong(c).project;
  r["tracks"][0]["name"] = "renamed";
  saveSong(r, c);
  CHECK(readSong(c).project["tracks"][0]["name"] == "renamed" && readFile(dir.path() + "/cc.before-openstudio.song") == readFile(TEST_DATA "/ccprobe.song"));
  // what the format cannot hold is said
  json w = full();
  w["tracks"][1]["playbackOffset"] = 0.5;
  w["tracks"][2]["fx"]["slots"].push_back({{"id", "z"}, {"name", "Builtin"}, {"pluginId", "sonora.eq8"}});
  w["snapshots"] = json::array({{{"id", "s"}}});
  const QString said = writeSong(w).warnings.join('\n');
  CHECK(said.contains("playbackOffset") && said.contains("Builtin") && said.contains("snapshots"));
  return 0;
}

static int testMidi() {
  // running status, zero-velocity note off, tempo, 3/4, F minor, marker, text encoding, sysex
  auto chunk = [](const char* hex) { const QByteArray d = QByteArray::fromHex(hex); return "MTrk" + QByteArray("\0\0\0", 3) + char(d.size()) + d; };
  const QByteArray smf = "MThd" + QByteArray::fromHex("00000006 0001 0002 0060")
    + chunk("00FF5103061A80 00FF580403021808 00FF5902FC01 60FF0603567273 00FF2F00")
    + chunk("00FF03024261 00903C64 603C00 004050 604000 00E00040 00B0077F 00F0030102F7 00FF2F00");
  const Imported r = parseMidi(smf, "x");
  show("midi", r.warnings);
  const json& p = r.project;
  CHECK(r.warnings.isEmpty() && p["tracks"].size() == 1 && p["tracks"][0]["name"] == "Ba");
  CHECK(near(p["tempoMap"]["tempi"][0]["bpm"], 150) && p["tempoMap"]["timeSigs"][0]["num"] == 3 && p["keyEvents"][0]["root"] == 5 && p["keyEvents"][0]["scale"] == "minor");
  CHECK(p["markers"][0]["name"] == "Vrs" && p["markers"][0]["position"] == 1.0);
  const json& m = p["tracks"][0]["clips"][0]["takes"][0]["source"]["midi"];
  CHECK(m["notes"].size() == 2 && m["notes"][1]["pitch"] == 64 && m["notes"][1]["velocity"] == 80 && m["notes"][1]["startQn"] == 1.0 && m["notes"][1]["lengthQn"] == 1.0);
  CHECK(m["events"].size() == 3 && m["events"][0]["value"] == 0 && m["events"][2]["bytesBase64"] == "AQI=");
  const Exported w = writeMidi(p);
  const json g = parseMidi(w.data, "x").project;
  const json& n = g["tracks"][0]["clips"][0]["takes"][0]["source"]["midi"];
  CHECK(w.warnings.isEmpty() && n["notes"].size() == 2 && n["events"].size() == 3 && n["events"][2]["bytesBase64"] == "AQI=" && g["tempoMap"] == p["tempoMap"] && g["keyEvents"] == p["keyEvents"] && g["markers"][0]["position"] == 1.0);
  const Exported f = writeMidi(full());
  const json h = parseMidi(f.data, "y").project;
  CHECK(h["tracks"].size() == 1 && h["tempoMap"]["timeSigs"] == full()["tempoMap"]["timeSigs"] && f.warnings.join(' ').contains("Audio"));
  const json& hm = h["tracks"][0]["clips"][0]["takes"][0]["source"]["midi"];
  CHECK(hm["notes"].size() == 3 && hm["notes"][0]["startQn"] == 3.0 && near(hm["notes"][1]["startQn"], 4.3333333, 1e-3) && hm["events"].size() > 60);  // the bend ramp is spelled out
  json lp = p;
  lp["tracks"][0]["clips"][0]["loopSource"] = true;
  lp["tracks"][0]["clips"][0]["length"] = 7.5;
  CHECK(parseMidi(writeMidi(lp).data, "l").project["tracks"][0]["clips"][0]["takes"][0]["source"]["midi"]["notes"].size() == 6);
  CHECK(fails([] { parseMidi("MThd", "x"); }) && fails([] { parseMidi("RIFF1234567890", "x"); }));
  for (qsizetype i = 14; i < smf.size(); ++i) parseMidi(smf.left(i), "x");
  quint32 s = 7;
  for (int i = 0; i < 2000; ++i) { QByteArray b = smf; for (int k = 0; k < 3; ++k) { s = s * 1103515245 + 12345; b[(s >> 8) % b.size()] = char(s >> 16); } try { writeMidi(parseMidi(b, "x").project); } catch (const FormatError&) {} }
  return 0;
}

static int testDawproject() {
  QTemporaryDir dir;
  const QString src = TEST_DATA "/canon.dawproject";
  const QByteArray raw = readFile(src);
  const Imported r = parseDawproject(raw, src, dir.path() + "/Media");
  const json& p = r.project;
  show("canon", r.warnings);
  CHECK(p["metadata"]["title"] == "Canon" && p["metadata"]["artist"] == "hifa-lang" && p["tempoMap"]["tempi"].size() == 1 && p["tempoMap"]["tempi"][0]["bpm"] == 150.0);
  CHECK(p["tracks"].size() == 3 && p["master"]["name"] == "Master" && p["master"]["volume"] == 1.0);
  const json &pn = p["tracks"][0], &gt = p["tracks"][1], &fx = p["tracks"][2];
  CHECK(pn["name"] == "Acoustic Piano (Nektar)" && pn["kind"] == "INSTRUMENT" && near(pn["volume"], 0.316228) && pn["pan"] == 0.0 && quint32(pn["color"].get<qint64>()) == 0xFF9549CBu);
  CHECK(gt["kind"] == "AUDIO" && fx["kind"] == "AUX" && pn["sends"].size() == 1 && pn["sends"][0]["targetTrackId"] == fx["id"] && pn["sends"][0]["level"] == 0.0 && !fx.contains("sends") && pn["output"]["kind"] == "MASTER");
  CHECK(pn["clips"].size() == 1 && pn["clips"][0]["position"] == 4.0 && pn["clips"][0]["length"] == 36.0);
  const json& m = pn["clips"][0]["takes"][0]["source"]["midi"];
  CHECK(m["notes"].size() == 27 && m["notes"][0]["pitch"] == 64 && m["notes"][0]["velocity"] == 100);
  CHECK(gt["clips"].size() == 1 && gt["clips"][0]["position"] == 0.0 && gt["clips"][0]["length"] == 48.0);
  CHECK(!gt["clips"][0]["takes"][0].contains("playRate"));  // 48 beats at 150 BPM = 19.2 s of a 19.2 s file
  const QString wav = QString::fromStdString(p["pool"]["sources"][0]["path"]);
  CHECK(wav == dir.path() + "/Media/canon_guitar_150bpm.wav" && readFile(wav).startsWith("RIFF") && p["pool"]["sources"][0]["lengthFrames"] == qint64(846720));
  parseDawproject(raw, src, dir.path() + "/Media");
  CHECK(QDir(dir.path() + "/Media").entryList(QDir::Files).size() == 1);  // same file again: reused
  { QFile f(wav); CHECK(f.open(QIODevice::WriteOnly)); f.write("mine"); }
  parseDawproject(raw, src, dir.path() + "/Media");
  CHECK(readFile(wav) == "mine" && QDir(dir.path() + "/Media").entryList(QDir::Files).size() == 2);

  const json q = parseDawproject(raw, src, dir.path() + "/M2").project;
  const Exported e = writeDawproject(q);
  const Imported r2 = parseDawproject(e.data, "again.dawproject", dir.path() + "/M3");
  const json& g = r2.project;
  CHECK(g["tracks"].size() == 3 && g["tracks"][0]["clips"][0]["takes"][0]["source"]["midi"]["notes"].size() == 27 && g["tracks"][1]["clips"][0]["length"] == 48.0 && near(g["tracks"][0]["volume"], 0.316228));
  CHECK(readFile(QString::fromStdString(g["pool"]["sources"][0]["path"])) == *Zip::read(raw).find("audio/canon_guitar_150bpm.wav"));

  const Exported f = writeDawproject(full());
  show("dawproject export", f.warnings);
  const Imported r3 = parseDawproject(f.data, "full.dawproject", dir.path() + "/M4");
  show("dawproject re-import", r3.warnings);
  const json& h = r3.project;
  const json &a = item(h["tracks"], "Audio"), &i = item(h["tracks"], "Synth");
  CHECK(a["parentId"] == item(h["tracks"], "Folder")["id"] && a["output"]["targetTrackId"] == item(h["tracks"], "Bus")["id"] && near(a["pan"], 0.5) && near(a["volume"], 0.5) && a["color"] == -16711936);
  CHECK(a["sends"][0]["point"] == "PRE_FADER" && near(a["sends"][0]["level"], 0.3) && a["automation"][0]["target"] == "volume" && near(a["automation"][0]["points"][1]["value"], 0.25));
  const json &c = a["clips"][0], &t = c["takes"][0];
  CHECK(near(c["position"], 2) && near(c["length"], 2.5 * 100 / 60) && near(t["startOffset"], 0.75) && near(t["playRate"], 1.5) && near(c["fadeIn"]["length"], 0.25));
  CHECK(h["tempoMap"]["timeSigs"] == full()["tempoMap"]["timeSigs"] && h["tempoMap"]["tempi"][1]["bpm"] == 140.0 && h["markers"][0]["position"] == 3.0);
  const json& im = i["clips"][0]["takes"][0]["source"]["midi"];
  CHECK(i["fx"]["slots"].size() == 2 && i["fx"]["slots"][0]["pluginId"] == "vst3:00112233445566778899AABBCCDDEEFF" && i["fx"]["slots"][0].contains("stateBase64") && i["fx"]["slots"][1]["enabled"] == false);
  CHECK(im["notes"].size() == 3 && im["notes"][1]["velocity"] == 1 && im["events"].size() == 3);
  int bends = 0;
  for (const auto& ev : im["events"]) if (ev["kind"] == "PITCH_BEND") { ++bends; CHECK(ev["value"] == -8192 || ev["value"] == 8191); }
  CHECK(bends == 2);
  if (const QByteArray out = qgetenv("FORMAT_TEST_OUT"); !out.isEmpty()) {  // for a check against Project.xsd by hand
    writeFileAtomic(out + "/full.xml", *Zip::read(f.data).find("project.xml"));
    writeFileAtomic(out + "/canon.xml", *Zip::read(e.data).find("project.xml"));
    writeFileAtomic(out + "/meta.xml", *Zip::read(f.data).find("metadata.xml"));
    writeFileAtomic(out + "/scratch.song", writeSong(full()).archive);
    writeFileAtomic(out + "/full.mid", writeMidi(full()).data);
  }
  quint32 s = 9;
  const QByteArray x = *Zip::read(f.data).find("project.xml");
  for (int k = 0; k < 300; ++k) {
    QByteArray b = x;
    for (int n = 0; n < 4; ++n) { s = s * 1103515245 + 12345; b[(s >> 8) % b.size()] = "0<\"9-/x>"[(s >> 3) & 7]; }
    try { parseDawproject(repack(f.data, "project.xml", b), "x", dir.path() + "/M5"); } catch (const FormatError&) {}
  }
  return 0;
}

// the imported real session must sound in the engine
static int testEngine() {
  Doc d;
  EngineBridge b(&d);
  json p = readSong(TEST_DATA "/ccprobe.song").project;
  p["tracks"][0]["fx"]["slots"] = json::array({{{"id", "fx1"}, {"pluginId", "sonora.synth"}, {"position", "PRE_FADER"}}});
  d.edit("Import", [&](json& x) { x = p; });
  b.flush();
  auto& e = b.engine();
  e.setOfflineMode(true);
  e.play();
  std::vector<float> l(512), r(512);
  float* out[2] = {l.data(), r.data()};
  double peak = 0;
  for (int i = 0; i < 100; ++i) { e.processBlock(nullptr, 0, out, 2, 512); for (float x : l) peak = std::max(peak, double(std::fabs(x))); }
  std::printf("  engine peak %.3f\n", peak);
  CHECK(peak > 0.01);
  return 0;
}

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  int bad = 0;
  const std::pair<const char*, int (*)()> all[] = {{"ubjson", testUbjson}, {"archives", testArchives}, {"real song", testRealSong}, {"synthetic song", testSyntheticSong},
    {"song from scratch", testFromScratch}, {"midi", testMidi}, {"dawproject", testDawproject}, {"engine", testEngine}};
  for (const auto& [name, f] : all) {
    int r = 1;
    try { r = f(); } catch (const std::exception& e) { std::fprintf(stderr, "FAIL %s: %s\n", name, e.what()); }
    std::printf("%s %s\n", r ? "FAIL" : "ok  ", name);
    std::fflush(stdout);
    bad += r;
  }
  return bad;
}
