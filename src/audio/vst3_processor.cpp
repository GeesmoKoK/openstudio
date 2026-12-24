#include "vst3_processor.h"
#include <QCoreApplication>
#include <QThread>
#include <algorithm>
#include <cstring>
#include "plugin_scanner.h"
#include "sonora/processor_registry.h"

namespace tram {
namespace {
const bool registered = [] {
  sonora::ProcessorRegistry::dynamicFactory() = [](const std::string& id) -> std::unique_ptr<sonora::Processor> {
    if (id.rfind("vst3:", 0) != 0) return nullptr;
    return std::make_unique<Vst3Processor>(id.substr(5));
  };
  return true;
}();
}  // namespace

Vst3Processor::~Vst3Processor() {
  // Plugins expect to be destroyed on the UI thread; an offline render drops its engine on a worker.
  auto* app = QCoreApplication::instance();
  if (plugin_ && app && QThread::currentThread() != app->thread())
    QMetaObject::invokeMethod(app, [p = std::shared_ptr<pro::Vst3Plugin>(std::move(plugin_))] {}, Qt::QueuedConnection);
}

void Vst3Processor::prepare(double sampleRate, int maxBlock) {
  if (plugin_) {
    if (sampleRate != sr_ || maxBlock > plugin_->maxBlock()) plugin_->reconfigure(sampleRate, maxBlock);
  } else {
    const auto info = PluginScanner::instance().find(uid_);
    if (!info) { error_ = "plug-in not installed (VST3 " + uid_ + ")"; return; }
    std::string err;
    plugin_ = pro::Vst3Plugin::load(*info, sampleRate, maxBlock, err);
    if (!plugin_) { error_ = info->name + ": " + (err.empty() ? "could not be loaded" : err); return; }
    error_.clear();
    const auto& ps = plugin_->params();
    for (size_t i = 0; i < ps.size(); ++i)  // JUCE plugins add 2080 "MIDI CC ch|n" parameters just to receive controllers
      if (!ps[i].hidden && ps[i].name.rfind("MIDI CC ", 0) != 0) visible_.push_back((int)i);
    if (!kept_.empty()) loadState(kept_.data(), kept_.size()); else useKept_ = false;
  }
  sr_ = sampleRate;
  latency_ = plugin_->latencySamples();
}

void Vst3Processor::process(sonora::AudioBuf& a, const sonora::AudioBuf* sc, const sonora::MidiBuf& mi, sonora::MidiBuf& mo,
                            const sonora::TransportInfo& t) {
  if (!plugin_ || a.nch <= 0) return;  // missing: audio passes through
  const int cap = plugin_->maxBlock();
  int ev = 0;
  for (int done = 0; done < a.nframes;) {  // the engine may run longer blocks than the plugin was prepared for
    const int n = std::min(cap, a.nframes - done);
    float* io[64];
    const float* side[64];
    for (int c = 0; c < a.nch; ++c) io[c] = a.ch[c] + done;
    const int nSc = sc ? sc->nch : 0;
    for (int c = 0; c < nSc; ++c) side[c] = sc->ch[c] + done;
    int nIn = 0, nOut = 0;
    for (; ev < mi.n && ((int)mi.ev[ev].frame < done + n || done + n == a.nframes); ++ev) {
      const auto& e = mi.ev[ev];
      if (e.status < 0x80 || e.status >= 0xF0 || nIn >= kMidi) continue;
      in_[nIn++] = {e.status, e.d1, e.d2, (uint16_t)std::clamp((int)e.frame - done, 0, n - 1)};
    }
    pro::Transport tr;
    tr.tempo = t.bpm; tr.sigNum = t.tsNum; tr.sigDen = t.tsDen;
    tr.playing = t.playing; tr.recording = t.recording; tr.looping = t.looping;
    tr.samplePos = (int64_t)t.samplePos + (t.playing ? done : 0);
    tr.ppq = t.ppq + (t.playing && sr_ > 0 ? done / sr_ * t.bpm / 60 : 0);
    plugin_->process(io, a.nch, n, sc ? side : nullptr, nSc, in_, nIn, out_, (int)std::size(out_), nOut, tr);
    for (int i = 0; i < nOut; ++i) sonora::midiPush(mo, {(uint32_t)(done + out_[i].offset), out_[i].status, out_[i].d1, out_[i].d2, nullptr, 0});
    done += n;
  }
}

sonora::ParamInfo Vst3Processor::paramInfo(int i) const {
  const auto& p = plugin_->params()[(size_t)visible_[(size_t)i]];
  return {(int)p.id, p.name.c_str(), p.unit.c_str(), 0.f, 1.f, (float)p.def, p.steps > 0, p.steps > 0 ? p.steps + 1 : 0};
}

size_t Vst3Processor::saveState(uint8_t* buf, size_t cap) const {
  std::lock_guard<std::mutex> l(saveMx_);
  if (!buf || saved_.empty()) {
    if (useKept_ || !plugin_) saved_ = kept_;
    else if (!plugin_->getState(saved_)) saved_.clear();
  }
  const size_t n = saved_.size();
  if (buf && cap >= n) { std::copy(saved_.begin(), saved_.end(), buf); saved_.clear(); }
  return n;
}

bool Vst3Processor::loadState(const uint8_t* buf, size_t n) {
  kept_.assign(buf, buf + n);
  useKept_ = true;
  if (!plugin_) return true;  // kept for the day the plugin is back
  if (!plugin_->setState(kept_)) { error_ = plugin_->info().name + ": the plug-in did not accept its saved state"; return false; }
  useKept_ = false;
  latency_ = plugin_->latencySamples();
  return true;
}

bool Vst3Processor::takeEdited() {
  if (!plugin_ || !plugin_->takeEdited()) return false;
  useKept_ = false;
  return true;
}

bool Vst3Processor::serviceRestart() {
  if (!plugin_) return false;
  if (const int flags = plugin_->takeRestart()) plugin_->applyRestart(flags);
  const int now = plugin_->latencySamples();
  if (now == latency_) return false;
  latency_ = now;
  return true;
}
}  // namespace tram
