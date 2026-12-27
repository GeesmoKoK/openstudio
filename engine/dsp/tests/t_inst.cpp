#include "harness.h"
#include <cstdio>
using namespace sonora::dsp;
static MidiBuf mkMidi(std::vector<MidiEvent>& v) { return MidiBuf{v.data(), (int)v.size(), (int)v.size()}; }
static MidiEvent non(int n, int v = 100, int f = 0) { return {(uint32_t)f, 0x90, (uint8_t)n, (uint8_t)v, nullptr, 0}; }
static MidiEvent noff(int n, int f = 0) { return {(uint32_t)f, 0x80, (uint8_t)n, 0, nullptr, 0}; }
static double yinHz(const std::vector<float>& v, int a, float fmin = 60, float fmax = 3000) { float c; return detectPitchYin(v.data() + a, 4096, 48000, &c, fmin, fmax); }
// play events in first block, then run `n` frames
static Buf play(Processor& p, std::vector<MidiEvent> ev, int n, int blk = 512) { Buf b(2, n); MidiEvent oe[8]; MidiBuf mo{oe, 0, 8}; TransportInfo t = tinfo(); MidiBuf empty{nullptr, 0, 0};
  for (int off = 0; off < n; off += blk) { AudioBuf a = b.view(off, std::min(blk, n - off)); std::vector<MidiEvent> sub; for (auto e : ev) if ((int)e.frame >= off && (int)e.frame < off + blk) { e.frame -= off; sub.push_back(e); } MidiBuf mi = sub.empty() ? empty : mkMidi(sub); p.process(a, nullptr, mi, mo, t); } return b; }
static void wavWrite(const char* path, const std::vector<float>& d, int sr) { FILE* f = fopen(path, "wb"); uint32_t n = (uint32_t)d.size() * 2, v; auto w32 = [&](uint32_t x) { fwrite(&x, 4, 1, f); }; auto w16 = [&](uint16_t x) { fwrite(&x, 2, 1, f); }; fwrite("RIFF", 1, 4, f); w32(36 + n); fwrite("WAVEfmt ", 1, 8, f); w32(16); w16(1); w16(1); w32(sr); w32(sr * 2); w16(2); w16(16); fwrite("data", 1, 4, f); w32(n); for (float x : d) { int16_t s = (int16_t)(x * 32767); fwrite(&s, 2, 1, f); } (void)v; fclose(f); }

void test_synth() {
  { auto p = mk("sonora.synth"); setp(*p, "Filter Env Amt", 0); setp(*p, "Cutoff", 20000); setp(*p, "Mod1 Amount", 0); Buf b = play(*p, {non(69)}, 48000); double f = yinHz(b.d[0], 20000); CHECK(std::fabs(f - 440) < 3, "synth A4 = %f", f); CHECK(rms(b.d[0], 20000, 40000) > 0.02, "synth level %f", rms(b.d[0], 20000, 40000));
    // after note-off it goes silent
    auto q = mk("sonora.synth"); setp(*q, "Amp Release", 0.05f); Buf c = play(*q, {non(69), noff(69, 12000)}, 48000); CHECK(rms(c.d[0], 36000, 48000) < 1e-4 && rms(c.d[0], 6000, 11000) > 0.01, "release tail %g", rms(c.d[0], 36000, 48000)); }
  { auto p = mk("sonora.synth"); setp(*p, "Mod1 Amount", 0); Buf lo = play(*p, {non(60, 30)}, 24000); auto q = mk("sonora.synth"); setp(*q, "Mod1 Amount", 0); Buf hi = play(*q, {non(60, 127)}, 24000); CHECK(rms(hi.d[0], 8000, 20000) > rms(lo.d[0], 8000, 20000) * 1.5, "velocity scaling"); }
  { auto p = mk("sonora.synth"); setp(*p, "Mod1 Amount", 0); Buf b = play(*p, {non(60), non(64), non(67)}, 48000); double a = binDb(b.d[0], 20000, 40000, 261.63), e = binDb(b.d[0], 20000, 40000, 329.63), g = binDb(b.d[0], 20000, 40000, 392.0); CHECK(a > -40 && e > -40 && g > -40, "polyphony C-E-G %f %f %f", a, e, g); }
  { auto p = mk("sonora.synth"); setp(*p, "Unison Voices", 7); setp(*p, "Unison Detune", 30); setp(*p, "Mod1 Amount", 0); Buf b = play(*p, {non(57)}, 48000); CHECK(rms(b.d[0], 20000, 40000) > 0.01 && std::fabs(rms(b.d[0], 20000, 40000) - rms(b.d[1], 20000, 40000)) / rms(b.d[0], 20000, 40000) < 1.0, "unison"); }
  { auto lp = [&](float cut) { auto p = mk("sonora.synth"); setp(*p, "Filter Env Amt", 0); setp(*p, "Mod1 Amount", 0); setp(*p, "Cutoff", cut); setp(*p, "Key Track", 0); Buf b = play(*p, {non(48)}, 32000); return binDb(b.d[0], 16000, 32000, 130.81 * 12) ; }; double lo = lp(400), hi = lp(12000); CHECK(hi > lo + 20, "filter cutoff %f vs %f", lo, hi); }
  { auto p = mk("sonora.synth"); setp(*p, "Arp On", 1); setp(*p, "Arp Rate", 4); setp(*p, "Arp Gate", 0.3f); setp(*p, "Mod1 Amount", 0); setp(*p, "Amp Attack", 0.001f); setp(*p, "Amp Release", 0.01f); setp(*p, "Amp Decay", 0.05f); setp(*p, "Amp Sustain", 0.3f); Buf b = play(*p, {non(60), non(64), non(67)}, 48000 * 2, 512);
    std::vector<float> env(b.n); float e = 0; for (int i = 0; i < b.n; ++i) { e += 0.005f * (std::fabs(b.d[0][i]) - e); env[i] = e; } float mx = *std::max_element(env.begin(), env.end()); int ons = 0; bool hi = false; for (int i = 0; i < b.n; ++i) { if (!hi && env[i] > 0.5f * mx) { hi = true; ++ons; } else if (hi && env[i] < 0.2f * mx) hi = false; }
    CHECK(ons >= 7 && ons <= 9, "arp steps (1/8 @120bpm = 8 per 2 s): %d", ons); }
  { auto p = mk("sonora.synth"); setp(*p, "Mono", 1); setp(*p, "Glide", 0.1f); Buf b = play(*p, {non(60), non(72, 100, 12000)}, 36000); CHECK(rms(b.d[0], 30000, 36000) > 0.01, "mono glide"); }
  { auto p = mk("sonora.fm"); setp(*p, "Algorithm", 7); for (int o = 2; o <= 4; ++o) { char n[24]; std::snprintf(n, 24, "Op%d Level", o); setp(*p, n, 0); } setp(*p, "Op1 Ratio", 1); Buf b = play(*p, {non(69)}, 48000); double f = yinHz(b.d[0], 20000); CHECK(std::fabs(f - 440) < 3, "fm A4 %f", f); }
  { auto p = mk("sonora.fm"); setp(*p, "Algorithm", 0); setp(*p, "Op2 Level", 1.f); setp(*p, "Op2 Ratio", 3); Buf b = play(*p, {non(57)}, 48000); double h = binDb(b.d[0], 20000, 40000, 220 * 4); CHECK(h > -50, "fm sidebands %f", h); }
  { auto p = mk("sonora.organ"); Buf b = play(*p, {non(57)}, 48000); double f = yinHz(b.d[0], 20000); CHECK(std::fabs(f - 220) < 3 || std::fabs(f - 110) < 2, "organ A3 %f", f); CHECK(rms(b.d[0], 20000, 40000) > 0.01, "organ level"); }
  { auto p = mk("sonora.piano"); Buf b = play(*p, {non(57)}, 60000); double f = yinHz(b.d[0], 6000, 100, 1000); CHECK(std::fabs(f - 220) < 4, "piano A3 %f", f); CHECK(rms(b.d[0], 6000, 12000) > rms(b.d[0], 50000, 56000), "piano decays");
    auto q = mk("sonora.piano"); setp(*q, "Type", 1); Buf c = play(*q, {non(57)}, 48000); double g = yinHz(c.d[0], 6000, 100, 1000); CHECK(std::fabs(g - 220) < 4, "EP A3 %f", g); }
  { auto p = mk("sonora.drums"); Buf b = play(*p, {non(36)}, 24000); CHECK(peak(b.d[0], 0, 24000) > 0.1, "kick output"); setp(*p, "P1 Kick Level", -48); p->reset(); Buf c = play(*p, {non(36)}, 24000); CHECK(peak(c.d[0], 0, 24000) < 0.01, "pad level");
    auto q = mk("sonora.drums"); Buf d = play(*q, {non(39), non(38, 100, 3000)}, 24000); // open hat then closed hat chokes it
    auto q2 = mk("sonora.drums"); Buf e = play(*q2, {non(39)}, 24000); CHECK(rms(d.d[0], 12000, 24000) < rms(e.d[0], 12000, 24000) * 0.5, "choke group %g vs %g", rms(d.d[0], 12000, 24000), rms(e.d[0], 12000, 24000)); }
}

// ---- minimal SF2 generator (one preset, one mono 16-bit looping sample) to exercise TinySoundFont end to end
static void chunk(std::vector<uint8_t>& o, const char* id, const std::vector<uint8_t>& d) { o.insert(o.end(), id, id + 4); uint32_t n = (uint32_t)d.size(); for (int i = 0; i < 4; ++i) o.push_back((n >> (8 * i)) & 255); o.insert(o.end(), d.begin(), d.end()); if (n & 1) o.push_back(0); }
static void w16(std::vector<uint8_t>& o, int v) { o.push_back(v & 255); o.push_back((v >> 8) & 255); } static void w32(std::vector<uint8_t>& o, uint32_t v) { for (int i = 0; i < 4; ++i) o.push_back((v >> (8 * i)) & 255); }
static void nm(std::vector<uint8_t>& o, const char* s) { char b[20] = {}; std::strncpy(b, s, 19); o.insert(o.end(), b, b + 20); }
static std::vector<uint8_t> makeSf2(const std::vector<float>& smp, int sr, int root) {
  std::vector<uint8_t> info; { std::vector<uint8_t> v; w16(v, 2); w16(v, 1); chunk(info, "ifil", v); std::vector<uint8_t> n = {'E', 'M', '8', '0', '0', '0', 0, 0}; chunk(info, "isng", n); std::vector<uint8_t> nn = {'T', 'e', 's', 't', 0, 0}; chunk(info, "INAM", nn); }
  std::vector<uint8_t> sd; for (float x : smp) w16(sd, (int16_t)(x * 32767)); for (int i = 0; i < 46; ++i) w16(sd, 0);
  std::vector<uint8_t> ph; nm(ph, "Preset"); w16(ph, 0); w16(ph, 0); w16(ph, 0); w32(ph, 0); w32(ph, 0); w32(ph, 0); nm(ph, "EOP"); w16(ph, 0); w16(ph, 0); w16(ph, 1); w32(ph, 0); w32(ph, 0); w32(ph, 0);
  std::vector<uint8_t> pb; w16(pb, 0); w16(pb, 0); w16(pb, 1); w16(pb, 0); std::vector<uint8_t> pm(10, 0); std::vector<uint8_t> pg; w16(pg, 41); w16(pg, 0); w16(pg, 0); w16(pg, 0);
  std::vector<uint8_t> in; nm(in, "Inst"); w16(in, 0); nm(in, "EOI"); w16(in, 1);
  std::vector<uint8_t> ib; w16(ib, 0); w16(ib, 0); w16(ib, 3); w16(ib, 0); std::vector<uint8_t> im(10, 0);
  std::vector<uint8_t> ig; w16(ig, 54); w16(ig, 1); /*sampleModes=1 loop*/ w16(ig, 58); w16(ig, root); /*overridingRootKey*/ w16(ig, 53); w16(ig, 0); w16(ig, 0); w16(ig, 0);
  std::vector<uint8_t> sh; nm(sh, "Smp"); w32(sh, 0); w32(sh, (uint32_t)smp.size()); w32(sh, 0); w32(sh, (uint32_t)smp.size() - 1); w32(sh, sr); sh.push_back((uint8_t)root); sh.push_back(0); w16(sh, 0); w16(sh, 1); nm(sh, "EOS"); w32(sh, 0); w32(sh, 0); w32(sh, 0); w32(sh, 0); w32(sh, 0); sh.push_back(0); sh.push_back(0); w16(sh, 0); w16(sh, 0);
  std::vector<uint8_t> pd; chunk(pd, "phdr", ph); chunk(pd, "pbag", pb); chunk(pd, "pmod", pm); chunk(pd, "pgen", pg); chunk(pd, "inst", in); chunk(pd, "ibag", ib); chunk(pd, "imod", im); chunk(pd, "igen", ig); chunk(pd, "shdr", sh);
  auto list = [&](const char* t, const std::vector<uint8_t>& body) { std::vector<uint8_t> d(t, t + 4); d.insert(d.end(), body.begin(), body.end()); return d; };
  std::vector<uint8_t> sd2; chunk(sd2, "smpl", sd); std::vector<uint8_t> body = {'s', 'f', 'b', 'k'}; chunk(body, "LIST", list("INFO", info)); chunk(body, "LIST", list("sdta", sd2)); chunk(body, "LIST", list("pdta", pd));
  std::vector<uint8_t> out; chunk(out, "RIFF", body); return out; }

void test_sampler() {
  const int sr = 48000; std::vector<float> s(sr); for (int i = 0; i < sr; ++i) s[i] = 0.5f * std::sin(2 * M_PI * 440.0 * i / sr); std::vector<float> s2(sr); for (int i = 0; i < sr; ++i) s2[i] = 0.5f * std::sin(2 * M_PI * 880.0 * i / sr);
  wavWrite("/tmp/sonora_t_a440.wav", s, sr); wavWrite("/tmp/sonora_t_a880.wav", s2, sr);
  { WavData w; CHECK(loadWavFile("/tmp/sonora_t_a440.wav", w) && w.frames == sr && w.channels == 1 && w.sampleRate == sr, "wav loader"); }
  { auto p = mk("sonora.sampler"); auto* sl = dynamic_cast<SampleLoadable*>(p.get()); CHECK(sl && sl->loadFile("/tmp/sonora_t_a440.wav"), "load wav"); setp(*p, "Release Add", 0.05f);
    Buf b = play(*p, {non(60)}, 48000); double f = yinHz(b.d[0], 20000, 100, 2000); CHECK(std::fabs(f - 440) < 3, "wav root 60 plays at source pitch %f (note 60 -> root)", f); }
  { std::FILE* f = fopen("/tmp/sonora_t.sfz", "w"); fputs("<control> default_path=/tmp/\n<global> ampeg_release=0.05 sw_lokey=12 sw_hikey=13\n<group> lokey=c3 hikey=c5 pitch_keycenter=69\n<region> sample=sonora_t_a440.wav lovel=1 hivel=64\n<region> sample=sonora_t_a880.wav lovel=65 hivel=127\n<group> lokey=c1 hikey=b1 sw_last=12 pitch_keycenter=69 loop_mode=loop_continuous\n<region> sample=sonora_t_a440.wav\n", f); fclose(f);
    auto p = mk("sonora.sampler"); auto* sl = dynamic_cast<SampleLoadable*>(p.get()); CHECK(sl->loadFile("/tmp/sonora_t.sfz"), "load sfz");
    Buf a = play(*p, {non(69, 30)}, 30000); double f1 = yinHz(a.d[0], 8000, 100, 2000); p->reset(); Buf b = play(*p, {non(69, 120)}, 30000); double f2 = yinHz(b.d[0], 8000, 100, 2000); CHECK(std::fabs(f1 - 440) < 3 && std::fabs(f2 - 880) < 5, "velocity layers %f %f", f1, f2);
    p->reset(); Buf c = play(*p, {non(72, 30)}, 30000); double f3 = yinHz(c.d[0], 8000, 200, 2000); CHECK(std::fabs(f3 - 523.25) < 5, "transposed note %f", f3);
    p->reset(); Buf d = play(*p, {non(70, 30)}, 30000); double f4 = yinHz(d.d[0], 8000, 100, 2000); CHECK(std::fabs(f4 - 440 * std::pow(2.0, 1 / 12.0)) < 4, "semitone up %f", f4);
    p->reset(); Buf e = play(*p, {non(30)}, 20000); CHECK(rms(e.d[0], 0, 20000) < 1e-5, "key-switch region silent without switch"); p->reset(); Buf g = play(*p, {non(12), non(30, 100, 500)}, 20000); CHECK(rms(g.d[0], 5000, 20000) > 0.01, "key switch enables region"); }
  { auto sf = makeSf2(s, sr, 69); FILE* f = fopen("/tmp/sonora_t.sf2", "wb"); fwrite(sf.data(), 1, sf.size(), f); fclose(f); auto p = mk("sonora.sampler"); auto* sl = dynamic_cast<SampleLoadable*>(p.get()); bool ok = sl->loadFile("/tmp/sonora_t.sf2"); CHECK(ok, "SF2 load (TinySoundFont)");
    if (ok) { Buf b = play(*p, {non(81)}, 40000); double f0 = yinHz(b.d[0], 10000, 200, 2000); CHECK(std::fabs(f0 - 880) < 8 && rms(b.d[0], 10000, 30000) > 0.01, "SF2 note 81 -> %f", f0); } }
  { // damaged files are refused or play something, and never take the program with them
    auto sf = makeSf2(std::vector<float>(s.begin(), s.begin() + 200), sr, 69); uint32_t seed = 7; int loaded = 0;
    for (int k = 0; k < 400; ++k) { auto bad = sf; for (int n = 0; n < 1 + k % 4; ++n) { seed = seed * 1664525u + 1013904223u; bad[(seed >> 8) % bad.size()] = uint8_t(k % 2 ? 0xff : seed >> 24); } if (k % 10 == 9) bad.resize(bad.size() * (k % 7 + 1) / 8);
      FILE* f = fopen("/tmp/sonora_t_bad.sf2", "wb"); fwrite(bad.data(), 1, bad.size(), f); fclose(f); auto p = mk("sonora.sampler"); if (p->loadSound(0, "/tmp/sonora_t_bad.sf2")) { ++loaded; play(*p, {non(81)}, 2000); } }
    remove("/tmp/sonora_t_bad.sf2"); CHECK(loaded > 50 && loaded < 400, "damaged SF2: %d of 400 load", loaded); }
  { // state roundtrip restores the loaded file
    auto p = mk("sonora.sampler"); dynamic_cast<SampleLoadable*>(p.get())->loadFile("/tmp/sonora_t_a440.wav"); size_t n = p->saveState(nullptr, 0); std::vector<uint8_t> st(n); p->saveState(st.data(), n); auto q = mk("sonora.sampler"); CHECK(q->loadState(st.data(), n), "state"); Buf b = play(*q, {non(60)}, 20000); CHECK(rms(b.d[0], 5000, 20000) > 0.05, "sampler state restores sample"); }
  { auto p = mk("sonora.drums"); auto* pl = dynamic_cast<PadLoadable*>(p.get()); CHECK(pl && pl->loadPadSample(1, "/tmp/sonora_t_a440.wav"), "load pad sample"); Buf b = play(*p, {non(37)}, 20000); double f = yinHz(b.d[0], 6000, 100, 2000); CHECK(std::fabs(f - 440) < 4, "pad sample plays %f", f); }
}
