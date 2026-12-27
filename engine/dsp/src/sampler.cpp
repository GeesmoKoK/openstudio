// sonora.sampler (WAV / SFZ / SF2 via TinySoundFont) and sonora.drums (16 pads)
#define TSF_IMPLEMENTATION
#include "../third_party/tsf.h"
#include "base.h"
#include "inst.h"
#include "sonora/dsp_api.h"
#include <filesystem>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
namespace sonora { namespace dsp {
namespace {
struct Sample { std::vector<float> d; int ch = 1; double sr = 44100; int frames = 0; int loopS = -1, loopE = -1; };
struct Zone {
  int sample = -1, lokey = 0, hikey = 127, lovel = 1, hivel = 127, root = 60, loopMode = 0 /*0 none 1 oneshot 2 cont 3 sustain*/, loopS = -1, loopE = -1, offset = 0, end = -1, swLast = -1, seqLen = 1, seqPos = 1, group = 0, offBy = 0, release = 0;
  float tune = 0, vol = 0, pan = 0, att = 0.001f, dec = 0.f, sus = 1.f, rel = 0.02f, keytrack = 100, veltrack = 1.f, cut = 0;
};
struct Patch { std::vector<std::unique_ptr<Sample>> smp; std::vector<Zone> zones; int swLo = -1, swHi = -1, swDefault = -1; std::string name; };
int noteNum(const std::string& s) {
  if (s.empty()) return 0; if (std::isdigit((unsigned char)s[0]) || s[0] == '-') return std::atoi(s.c_str());
  static const int base[7] = {9, 11, 0, 2, 4, 5, 7}; int c = std::tolower(s[0]) - 'a'; if (c < 0 || c > 6) return 0; int n = base[c]; size_t i = 1; if (i < s.size() && (s[i] == '#')) { ++n; ++i; } else if (i < s.size() && s[i] == 'b') { --n; ++i; }
  int oct = std::atoi(s.c_str() + i); return n + 12 * (oct + 1);
}
std::string dirOf(const std::string& p) { size_t k = p.find_last_of("/\\"); return k == std::string::npos ? "" : p.substr(0, k + 1); }
bool loadSample(const std::string& path, Sample& s) { WavData w; if (!loadWavFile(path, w)) return false; s.ch = std::min(2, w.channels); s.sr = w.sampleRate; s.frames = w.frames; s.d.resize((size_t)w.frames * s.ch); for (int i = 0; i < w.frames; ++i) for (int c = 0; c < s.ch; ++c) s.d[(size_t)i * s.ch + c] = w.data[(size_t)i * w.channels + c]; return true; }
void applyOp(Zone& z, Patch& pa, const std::string& k, const std::string& v, const std::string& dir, std::map<std::string, int>& cache) {
  auto f = [&] { return (float)std::atof(v.c_str()); };
  if (k == "sample") { std::string path = std::filesystem::path(v).is_absolute() ? v : dir + v; for (auto& c : path) if (c == '\\') c = '/'; if (path.rfind("//", 0) == 0 && dir.rfind("//", 0) != 0 && dir.rfind("\\\\", 0) != 0) { z.sample = -1; return; }  /* no other computer's files */ auto it = cache.find(path); if (it == cache.end()) { auto s = std::make_unique<Sample>(); if (loadSample(path, *s)) { pa.smp.push_back(std::move(s)); it = cache.emplace(path, (int)pa.smp.size() - 1).first; } else { z.sample = -1; return; } } z.sample = it->second; }
  else if (k == "lokey") z.lokey = noteNum(v); else if (k == "hikey") z.hikey = noteNum(v); else if (k == "key") z.lokey = z.hikey = z.root = noteNum(v);
  else if (k == "pitch_keycenter") z.root = noteNum(v); else if (k == "lovel") z.lovel = (int)f(); else if (k == "hivel") z.hivel = (int)f(); else if (k == "tune") z.tune += f(); else if (k == "transpose") z.tune += 100 * f();
  else if (k == "volume") z.vol = f(); else if (k == "pan") z.pan = f() / 100.f; else if (k == "offset") z.offset = (int)f(); else if (k == "end") z.end = (int)f(); else if (k == "loop_start" || k == "loopstart") z.loopS = (int)f(); else if (k == "loop_end" || k == "loopend") z.loopE = (int)f();
  else if (k == "loop_mode" || k == "loopmode") z.loopMode = v == "one_shot" ? 1 : v == "loop_continuous" ? 2 : v == "loop_sustain" ? 3 : 0;
  else if (k == "ampeg_attack") z.att = f(); else if (k == "ampeg_decay") z.dec = f(); else if (k == "ampeg_sustain") z.sus = f() / 100.f; else if (k == "ampeg_release") z.rel = f();
  else if (k == "sw_last") z.swLast = noteNum(v); else if (k == "seq_length") z.seqLen = std::max(1, (int)f()); else if (k == "seq_position") z.seqPos = (int)f(); else if (k == "group") z.group = (int)f(); else if (k == "off_by") z.offBy = (int)f();
  else if (k == "trigger") z.release = v == "release" ? 1 : 0; else if (k == "pitch_keytrack") z.keytrack = f(); else if (k == "amp_veltrack") z.veltrack = f() / 100.f;
  else if (k == "sw_lokey") pa.swLo = noteNum(v); else if (k == "sw_hikey") pa.swHi = noteNum(v); else if (k == "sw_default") pa.swDefault = noteNum(v);
}
bool parseSfz(const std::string& path, Patch& pa) {
  std::ifstream in(path); if (!in) return false; std::stringstream ss; ss << in.rdbuf(); std::string text = ss.str(); std::string dir = dirOf(path), def;
  std::string clean; { std::istringstream ls(text); std::string line; while (std::getline(ls, line)) { size_t c = line.find("//"); if (c != std::string::npos) line = line.substr(0, c); clean += line + "\n"; } }
  Zone global, master, group, region; std::map<std::string, int> cache; int level = 0; /*0 none 1 global 2 master 3 group 4 region 5 control*/ bool inRegion = false; auto flush = [&] { if (inRegion && region.sample >= 0) pa.zones.push_back(region); inRegion = false; };
  size_t i = 0; auto skipWs = [&] { while (i < clean.size() && std::isspace((unsigned char)clean[i])) ++i; };
  while (true) { skipWs(); if (i >= clean.size()) break;
    if (clean[i] == '<') { size_t e = clean.find('>', i); if (e == std::string::npos) break; std::string h = clean.substr(i + 1, e - i - 1); i = e + 1; flush();
      if (h == "global") { global = Zone(); master = global; group = global; level = 1; } else if (h == "master") { master = global; group = master; level = 2; } else if (h == "group") { group = master; level = 3; } else if (h == "region") { region = group; inRegion = true; level = 4; } else if (h == "control") level = 5; else level = 0; continue; }
    size_t eq = clean.find('=', i); if (eq == std::string::npos) break; std::string key = clean.substr(i, eq - i); while (!key.empty() && std::isspace((unsigned char)key.back())) key.pop_back(); size_t vs = eq + 1; size_t ve = vs; // value runs to next " token=" or '<'
    while (ve < clean.size()) { if (clean[ve] == '<') break; if (std::isspace((unsigned char)clean[ve])) { size_t j = ve; while (j < clean.size() && std::isspace((unsigned char)clean[j])) ++j; size_t k = j; while (k < clean.size() && !std::isspace((unsigned char)clean[k]) && clean[k] != '=' && clean[k] != '<') ++k; if (k < clean.size() && clean[k] == '=' && k > j) break; if (j < clean.size() && clean[j] == '<') break; ve = k > j ? k : j; if (k == j) break; } else ++ve; }
    std::string val = clean.substr(vs, ve - vs); while (!val.empty() && std::isspace((unsigned char)val.back())) val.pop_back(); i = ve;
    if (level == 5) { if (key == "default_path") def = val; continue; } Zone& tgt = level == 1 ? global : level == 2 ? master : level == 3 ? group : region; applyOp(tgt, pa, key, val, (!def.empty() && def[0] == '/') ? def : dir + def, cache);
    if (level == 1) { master = global; group = global; } else if (level == 2) group = master; }
  flush(); for (auto& z : pa.zones) { if (z.sample >= 0 && z.loopE < 0 && (z.loopMode == 2 || z.loopMode == 3)) { z.loopS = 0; z.loopE = pa.smp[z.sample]->frames - 1; } }
  return !pa.zones.empty();
}
}

class Sampler : public InstBase, public SampleLoadable {
 public:
  static constexpr int NV = 64;
  enum { VOL, PAN, TUNE, ATT, REL, BENDR, PRESET, VELC, KSW, INTERP };
  Sampler() { add("Volume", "dB", -48, 12, 0); add("Pan", "", -1, 1, 0); add("Tune", "ct", -1200, 1200, 0); add("Attack Add", "s", 0, 4, 0); add("Release Add", "s", 0, 8, 0); add("Bend Range", "st", 0, 24, 2, true, 25); add("SF2 Preset", "", 0, 255, 0, true, 256); add("Vel Curve", "", 0.5f, 2.5f, 1.f); add("Key Switch", "", -1, 127, -1, true, 129); add("Interpolation", "", 0, 1, 1, true, 2); }
  ~Sampler() override { if (tsf_) tsf_close(tsf_); delete cur_.load(); for (auto* p : retired_) delete p; }
  // ---- loading (non-RT thread) ----
  bool loadFile(const std::string& path) override {
    std::string ext; size_t d = path.find_last_of('.'); if (d != std::string::npos) for (char c : path.substr(d + 1)) ext += (char)std::tolower(c);
    if (ext == "sf2") return loadSf2(path);
    auto* pa = new Patch; pa->name = path;
    if (ext == "sfz") { if (!parseSfz(path, *pa)) { delete pa; return false; } }
    else { auto s = std::make_unique<Sample>(); if (!loadSample(path, *s)) { delete pa; return false; } Zone z; z.sample = 0; z.root = 60; z.loopMode = 0; pa->smp.push_back(std::move(s)); pa->zones.push_back(z); }
    pa->swDefault = pa->swDefault; { std::lock_guard<std::mutex> g(mu_); path_ = path; } sf2Pending_.store(false); swap(pa); useSf2_ = false; return true;
  }
  bool loadSound(int slot, const std::string& path) override {
    if (slot) return false;
    if (!path.empty() && loadFile(path)) return true;
    { std::lock_guard<std::mutex> g(mu_); if (!path.empty() && path_.empty()) return false; path_.clear(); }
    sf2Pending_.store(false); swap(new Patch); useSf2_ = false; return path.empty();
  }
  // Single-sample convenience for hosts/tests: maps across [lo,hi] with the given root.
  void setSampleMap(const float* interleaved, int frames, int ch, double sr, int root, int lo = 0, int hi = 127) {
    auto* pa = new Patch; auto s = std::make_unique<Sample>(); s->ch = std::min(2, ch); s->sr = sr; s->frames = frames; s->d.assign(interleaved, interleaved + (size_t)frames * s->ch); Zone z; z.sample = 0; z.root = root; z.lokey = lo; z.hikey = hi; z.loopMode = 2; z.loopS = 0; z.loopE = frames - 1; pa->smp.push_back(std::move(s)); pa->zones.push_back(z); swap(pa); useSf2_ = false; }
  bool loadSf2(const std::string& path) {
    tsf* f = tsf_load_filename(path.c_str()); if (!f) return false; tsf_set_output(f, TSF_STEREO_INTERLEAVED, (int)sr_, 0.f); tsf_set_max_voices(f, 96); tsf_channel_set_presetindex(f, 0, 0);
    tsf* old; { std::lock_guard<std::mutex> g(mu_); old = tsfNew_; tsfNew_ = f; path_ = path; } sf2Pending_.store(true); if (old) tsf_close(old); return true; }
  int sf2PresetCount() const { return tsf_ ? tsf_get_presetcount(tsf_) : 0; }
  std::string loadedPath() const { std::lock_guard<std::mutex> g(const_cast<std::mutex&>(mu_)); return path_; }
  void onPrepare() override { if (sr_ != lastSr_) { lastSr_ = sr_; } scratch_.assign((size_t)maxBlock_ * 2 + 16, 0.f); allOff(); }
  void saveExtra(std::vector<uint8_t>& o) const override { std::string s = loadedPath(); putU32(o, (uint32_t)s.size()); o.insert(o.end(), s.begin(), s.end()); }
  bool loadExtra(const uint8_t* b, size_t n) override { if (n < 4) return true; uint32_t k = getU32(b); if (n < 4 + k || k == 0) return true; return loadFile(std::string((const char*)b + 4, k)); }
 protected:
  struct Voice { const Zone* z = nullptr; const Sample* s = nullptr; double pos = 0, ratio = 1; int note = 0; float gl = 0, gr = 0; ADSR env; bool gate = false, rel = false; uint32_t age = 0; bool loop = false; };
  void swap(Patch* p) { Patch* old = cur_.exchange(p); changed_.store(true); { std::lock_guard<std::mutex> g(mu_); if (old) { retired_.push_back(old); if (retired_.size() > 3) { delete retired_.front(); retired_.erase(retired_.begin()); } } } }
  void allOff() override { for (auto& v : voices_) { v.z = nullptr; v.env.st = ADSR::Off; v.env.v = 0; } if (tsf_) tsf_note_off_all(tsf_); }
  void sync() {
    if (changed_.exchange(false)) { for (auto& v : voices_) { v.z = nullptr; v.env.st = ADSR::Off; } used_ = cur_.load(); curSw_ = used_ ? used_->swDefault : -1; seq_ = 0; useSfz_ = true; }
    if (sf2Pending_.exchange(false)) { tsf* nf; { std::lock_guard<std::mutex> g(mu_); nf = tsfNew_; tsfNew_ = nullptr; } if (nf) { if (tsf_) { retiredTsf_.push_back(tsf_); if (retiredTsf_.size() > 2) { tsf_close(retiredTsf_.front()); retiredTsf_.erase(retiredTsf_.begin()); } } tsf_ = nf; useSfz_ = false; useSf2_ = true; presetApplied_ = -1; } }
  }
  void beginBlock() override { sync(); }
  void cc(int c, int v) override { if (useSf2_ && tsf_) tsf_channel_midi_control(tsf_, 0, c, v); }
  void noteOn(int note, int vel, int) override {
    if (useSf2_ && tsf_) { tsf_channel_note_on(tsf_, 0, note, vel / 127.f); return; }
    const Patch* pa = used_; if (!pa) return; if (pa->swLo >= 0 && note >= pa->swLo && note <= pa->swHi) { curSw_ = note; return; }
    int sw = pi(KSW) >= 0 ? pi(KSW) : curSw_; heldVel_[note] = vel; int s0 = seq_;
    for (const Zone& z : pa->zones) { if (z.release || note < z.lokey || note > z.hikey || vel < z.lovel || vel > z.hivel) continue; if (z.swLast >= 0 && z.swLast != sw) continue; if (z.seqLen > 1 && ((s0 % z.seqLen) + 1) != z.seqPos) continue; start(z, *pa, note, vel, false); }
    ++seq_; }
  void start(const Zone& z, const Patch& pa, int note, int vel, bool isRel) {
    if (z.sample < 0 || z.sample >= (int)pa.smp.size()) return; if (z.group) for (auto& v : voices_) if (v.z && v.z->offBy == z.group) { v.gate = false; v.env.off(); }
    Voice* t = nullptr; for (auto& v : voices_) if (!v.env.active()) { t = &v; break; } if (!t) { uint32_t o = ~0u; for (auto& v : voices_) if (v.age < o) { o = v.age; t = &v; } }
    Voice& v = *t; const Sample& s = *pa.smp[z.sample]; v = Voice(); v.z = &z; v.s = &s; v.note = note; v.age = ++age_; v.gate = !isRel; v.pos = z.offset; v.loop = (z.loopMode >= 2) && z.loopE > z.loopS;
    float cents = (note - z.root) * z.keytrack + z.tune + p(TUNE); v.ratio = std::pow(2.0, cents / 1200.0) * s.sr / sr_;
    float vg = std::pow(vel / 127.f, p(VELC) * 1.2f); float g = dB2lin(z.vol + p(VOL)) * (1.f - z.veltrack + z.veltrack * vg); float pn = clampf(z.pan + p(PAN), -1.f, 1.f);
    v.gl = g * std::cos((pn * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f; v.gr = g * std::sin((pn * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f;
    v.env.set(z.att + p(ATT), z.dec, z.sus, std::max(0.005f, z.rel + p(REL)), sr_); v.env.on(); if (z.loopMode == 1 || isRel) v.gate = false; }
  void noteOff(int note, int) override {
    if (useSf2_ && tsf_) { tsf_channel_note_off(tsf_, 0, note); return; }
    for (auto& v : voices_) if (v.z && v.gate && v.note == note) { v.gate = false; if (v.z->loopMode != 1) v.env.off(); }
    const Patch* pa = used_; if (!pa) return; int vel = heldVel_[note & 127]; for (const Zone& z : pa->zones) if (z.release && note >= z.lokey && note <= z.hikey && vel >= z.lovel && vel <= z.hivel) start(z, *pa, note, vel, true); }
  void render(AudioBuf& a, int from, int to) override {
    sync(); const int C = chans(a); if (C < 1) return; const int n = to - from;
    if (useSf2_ && tsf_) { if (presetApplied_ != pi(PRESET)) { int pc = tsf_get_presetcount(tsf_); if (pc > 0) tsf_channel_set_presetindex(tsf_, 0, std::min(pi(PRESET), pc - 1)); presetApplied_ = pi(PRESET); }
      tsf_channel_set_pitchrange(tsf_, 0, p(BENDR)); tsf_channel_set_pitchwheel(tsf_, 0, (int)(8192 + bend_ * 8191)); tsf_set_volume(tsf_, dB2lin(p(VOL)));
      int left = n, o = from; while (left > 0) { int k = std::min(left, maxBlock_); tsf_render_float(tsf_, scratch_.data(), k, 0); for (int i = 0; i < k; ++i) { a.ch[0][o + i] += scratch_[2 * i]; if (C > 1) a.ch[1][o + i] += scratch_[2 * i + 1]; } o += k; left -= k; } return; }
    const float bendRatio = std::pow(2.f, bend_ * p(BENDR) / 12.f); const bool herm = pb(INTERP);
    for (auto& v : voices_) { if (!v.z || !v.env.active()) continue; const Sample& s = *v.s; const int fr = (v.z->end > 0 ? std::min(v.z->end, s.frames) : s.frames), ch = s.ch; const float* d = s.d.data();
      for (int i = from; i < to; ++i) {
        float e = v.env.tick(); if (!v.env.active()) { v.z = nullptr; break; }
        long k = (long)v.pos; float fr_ = (float)(v.pos - k);
        if (v.loop && v.gate | (v.z->loopMode == 2)) { while (v.pos >= v.z->loopE) { v.pos -= (v.z->loopE - v.z->loopS); } k = (long)v.pos; fr_ = (float)(v.pos - k); }
        if (k >= fr - 1) { v.z = nullptr; v.env.st = ADSR::Off; break; }
        auto at = [&](long j, int c) { j = j < 0 ? 0 : (j >= fr ? fr - 1 : j); return d[j * ch + c]; };
        float sl, sr2; if (herm) { float y[2]; for (int c = 0; c < ch; ++c) { float y0 = at(k - 1, c), y1 = at(k, c), y2 = at(k + 1, c), y3 = at(k + 2, c); float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2); y[c] = ((c3 * fr_ + c2) * fr_ + c1) * fr_ + y1; } sl = y[0]; sr2 = ch > 1 ? y[1] : y[0]; }
        else { sl = at(k, 0) + (at(k + 1, 0) - at(k, 0)) * fr_; sr2 = ch > 1 ? at(k, 1) + (at(k + 1, 1) - at(k, 1)) * fr_ : sl; }
        a.ch[0][i] += sl * v.gl * e; if (C > 1) a.ch[1][i] += sr2 * v.gr * e; v.pos += v.ratio * bendRatio; } }
  }
 private:
  std::atomic<Patch*> cur_{nullptr}; std::atomic<bool> changed_{false}, sf2Pending_{false}; std::vector<Patch*> retired_; Patch* used_ = nullptr; std::mutex mu_; std::string path_;
  Voice voices_[NV]; uint32_t age_ = 0; int curSw_ = -1, seq_ = 0, heldVel_[128] = {}; bool useSf2_ = false, useSfz_ = true; tsf* tsf_ = nullptr; tsf* tsfNew_ = nullptr; std::vector<tsf*> retiredTsf_; int presetApplied_ = -1; std::vector<float> scratch_; double lastSr_ = 0;
};
SONORA_REGISTER("sonora.sampler", Sampler, "Instrument", "Sampler (WAV/SFZ/SF2)", true);

// ------------------------------------------------------------------ sonora.drums
class DrumMachine : public InstBase, public PadLoadable {
 public:
  static constexpr int NP = 16, NV = 32, PP = 8;
  DrumMachine() { add("Master", "dB", -36, 6, -3); add("Base Note", "", 0, 112, 36, true, 113); add("Humanize", "%", 0, 100, 0);
    static const char* nn[NP] = {"Kick", "Snare", "ClHat", "OpHat", "Clap", "TomL", "TomM", "TomH", "Rim", "Cowbell", "Crash", "Ride", "Shaker", "Clave", "Kick2", "Snap"}; static const int chk[NP] = {0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < NP; ++i) { const char* f[PP] = {"Level", "Pan", "Pitch", "Decay", "Choke", "Drive", "LP", "HP"}; for (int k = 0; k < PP; ++k) std::snprintf(nm_[i][k], 28, "P%d %s %s", i + 1, nn[i], f[k]);
      add(nm_[i][0], "dB", -48, 6, 0); add(nm_[i][1], "", -1, 1, 0); add(nm_[i][2], "st", -24, 24, 0); add(nm_[i][3], "s", 0.02f, 6, 6); add(nm_[i][4], "", 0, 8, (float)chk[i], true, 9); add(nm_[i][5], "dB", 0, 24, 0); add(nm_[i][6], "Hz", 200, 20000, 20000); add(nm_[i][7], "Hz", 20, 5000, 20); } }
  bool loadFile(const std::string& path) { return loadPadSample(0, path); }
  bool loadPadSample(int pad, const std::string& path) override { if (pad < 0 || pad >= NP) return false; auto s = std::make_shared<Sample>(); if (!loadSample(path, *s)) return false; { std::lock_guard<std::mutex> g(mu_); pending_[pad] = own_[pad] = s; } pendingFlag_.store(true); return true; }
  bool loadSound(int pad, const std::string& path) override {
    if (pad < 0 || pad >= NP) return false;
    if (!path.empty()) {
      if (loadPadSample(pad, path)) return true;
      static const auto none = std::make_shared<Sample>();  // no frames: the pad is silent, it does not go back to its built-in sound
      if (own_[pad] != none) { { std::lock_guard<std::mutex> g(mu_); pending_[pad] = own_[pad] = none; } pendingFlag_.store(true); }
      return false;
    }
    auto s = synth(pad); { std::lock_guard<std::mutex> g(mu_); pending_[pad] = s; own_[pad].reset(); } pendingFlag_.store(true); return true; }
  void onPrepare() override { for (int i = 0; i < NP; ++i) smp_[i] = own_[i] ? own_[i] : synth(i); for (auto& v : v_) v.on = false; }
 protected:
  struct Voice { bool on = false; std::shared_ptr<Sample> s; double pos = 0, ratio = 1; int pad = 0, group = 0; float gl = 0, gr = 0, env = 1, dec = 1; uint32_t age = 0; SVF lp[2], hp[2]; float drive = 1; };
  void allOff() override { for (auto& v : v_) v.on = false; }
  void noteOn(int note, int vel, int) override {
    int pad = note - pi(1); if (pad < 0 || pad >= NP || !smp_[pad]) return; int grp = pi(3 + pad * PP + 4); if (grp) for (auto& v : v_) if (v.on && v.group == grp) { v.env = std::min(v.env, 1.f); v.dec = 0.9f; /* fast choke */ v.on = v.on; v.group = -grp; }
    Voice* t = nullptr; for (auto& v : v_) if (!v.on) { t = &v; break; } if (!t) { uint32_t o = ~0u; for (auto& v : v_) if (v.age < o) { o = v.age; t = &v; } } Voice& v = *t; v = Voice(); v.on = true; v.s = smp_[pad]; v.pad = pad; v.group = grp; v.age = ++age_;
    int b = 3 + pad * PP; rng_ = rng_ * 1664525u + 1013904223u; float hum = p(2) * 0.01f * (((rng_ >> 8) / 16777216.f) - 0.5f); v.ratio = std::pow(2.0, (p(b + 2) + hum * 0.5f) / 12.0) * v.s->sr / sr_;
    float g = dB2lin(p(b)) * (vel / 127.f) * (1.f + hum); float pn = p(b + 1); v.gl = g * std::cos((pn * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f; v.gr = g * std::sin((pn * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f;
    v.dec = std::exp(-1.f / (p(b + 3) * (float)sr_ * 0.3f)); v.drive = dB2lin(p(b + 5)); for (int c = 0; c < 2; ++c) { v.lp[c].set(sr_, p(b + 6), 0.7f); v.hp[c].set(sr_, p(b + 7), 0.7f); } }
  void noteOff(int, int) override {}
  void beginBlock() override { if (pendingFlag_.exchange(false)) { std::lock_guard<std::mutex> g(mu_); for (int i = 0; i < NP; ++i) if (pending_[i]) { smp_[i] = pending_[i]; pending_[i].reset(); } for (auto& v : v_) v.on = false; } }
  void render(AudioBuf& a, int from, int to) override {
    const int C = chans(a); if (!C) return; const float m = dB2lin(p(0));
    for (auto& v : v_) { if (!v.on) continue; const Sample& s = *v.s; const int fr = s.frames; const bool lpOn = p(3 + v.pad * PP + 6) < 19999.f, hpOn = p(3 + v.pad * PP + 7) > 21.f; const bool choked = v.group < 0;
      for (int i = from; i < to; ++i) { long k = (long)v.pos; if (k >= fr - 1) { v.on = false; break; } float f = (float)(v.pos - k); float l = s.d[k * s.ch] + (s.d[(k + 1) * s.ch] - s.d[k * s.ch]) * f, r = s.ch > 1 ? s.d[k * s.ch + 1] + (s.d[(k + 1) * s.ch + 1] - s.d[k * s.ch + 1]) * f : l;
        if (v.drive > 1.001f) { l = fastTanh(l * v.drive); r = fastTanh(r * v.drive); } float lo, bp, hi; if (lpOn) { v.lp[0].tick(l, lo, bp, hi); l = lo; v.lp[1].tick(r, lo, bp, hi); r = lo; } if (hpOn) { v.hp[0].tick(l, lo, bp, hi); l = hi; v.hp[1].tick(r, lo, bp, hi); r = hi; }
        v.env *= v.dec; if (choked) v.env *= 0.995f; if (v.env < 1e-4f) { v.on = false; break; } a.ch[0][i] += l * v.gl * v.env * m; if (C > 1) a.ch[1][i] += r * v.gr * v.env * m; v.pos += v.ratio; } }
  }
 private:
  std::shared_ptr<Sample> synth(int kind) {
    auto s = std::make_shared<Sample>(); s->sr = sr_; double len = kind == 10 || kind == 11 ? 1.6 : (kind == 3 ? 0.6 : (kind == 14 ? 0.9 : 0.4)); s->frames = (int)(len * sr_); s->d.assign(s->frames, 0.f); uint32_t r = 12345 + kind * 777; auto nz = [&] { r ^= r << 13; r ^= r >> 17; r ^= r << 5; return (int32_t)r / 2147483648.f; };
    float hp = 0, hpx = 0, ph = 0, ph2 = 0, ph3 = 0; for (int i = 0; i < s->frames; ++i) { float t = i / (float)sr_, y = 0, n = nz(); float hn = n - hpx; hpx = n; hp = 0.7f * hp + 0.7f * hn; (void)hp;
      switch (kind) {
        case 0: { float f = 45.f + 120.f * std::exp(-t * 30.f); ph += f / (float)sr_; y = std::sin(2 * kPi * ph) * std::exp(-t * 7.f) + 0.3f * n * std::exp(-t * 200.f); break; }
        case 14: { float f = 38.f + 90.f * std::exp(-t * 18.f); ph += f / (float)sr_; y = fastTanh(2.f * std::sin(2 * kPi * ph)) * std::exp(-t * 3.f); break; }
        case 1: { ph += 190.f / (float)sr_; y = std::sin(2 * kPi * ph) * std::exp(-t * 25.f) * 0.6f + hn * std::exp(-t * 18.f) * 0.8f; break; }
        case 15: y = hn * std::exp(-t * 40.f); break;
        case 2: y = hn * std::exp(-t * 55.f) * 0.7f; break; case 3: y = hn * std::exp(-t * 7.f) * 0.6f; break; case 10: y = hn * std::exp(-t * 2.5f) * 0.7f; break; case 11: y = (hn * 0.5f + std::sin(2 * kPi * 6000.f * t)) * std::exp(-t * 3.5f) * 0.3f; break;
        case 4: { float e = 0; for (int b = 0; b < 4; ++b) { float tb = t - b * 0.011f; if (tb >= 0) e += std::exp(-tb * (b == 3 ? 28.f : 160.f)); } y = hn * e * 0.5f; break; }
        case 5: case 6: case 7: { float f0 = kind == 5 ? 90.f : kind == 6 ? 130.f : 190.f; float f = f0 * (1.f + 0.6f * std::exp(-t * 25.f)); ph += f / (float)sr_; y = std::sin(2 * kPi * ph) * std::exp(-t * 9.f); break; }
        case 8: { ph += 1700.f / (float)sr_; y = (std::sin(2 * kPi * ph) * 0.5f + hn * 0.8f) * std::exp(-t * 90.f); break; }
        case 9: { ph += 560.f / (float)sr_; ph2 += 845.f / (float)sr_; y = ((ph - std::floor(ph) < 0.5f ? 1.f : -1.f) + (ph2 - std::floor(ph2) < 0.5f ? 1.f : -1.f)) * 0.25f * std::exp(-t * 12.f); break; }
        case 12: y = hn * (0.5f + 0.5f * std::sin(2 * kPi * 12.f * t)) * std::exp(-t * 14.f) * 0.5f; break;
        default: { ph += 1200.f / (float)sr_; ph2 += 1900.f / (float)sr_; ph3 += 700.f / (float)sr_; y = (std::sin(2 * kPi * ph) + std::sin(2 * kPi * ph2) * 0.5f) * std::exp(-t * 35.f) * 0.5f; break; } }
      s->d[i] = clampf(y, -1.f, 1.f); }
    return s; }
  char nm_[NP][PP][28]; std::shared_ptr<Sample> smp_[NP], pending_[NP], own_[NP]; std::atomic<bool> pendingFlag_{false}; std::mutex mu_; Voice v_[NV]; uint32_t age_ = 0, rng_ = 3;
};
SONORA_REGISTER("sonora.drums", DrumMachine, "Instrument", "Drum Machine (16 Pads)", true);
}}
