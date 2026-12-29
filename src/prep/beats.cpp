// Beats of music with the network of "Beat This! Accurate beat tracking without DBN postprocessing" (Foscarin, Schlüter,
// Widmer, 2024): 50 frames a second of mel spectrum in, two numbers for each frame out.
#include <cmath>
#include <numeric>
#include "dsp/src/base.h"
#include "dsp_util.h"
#include "models.h"
#ifdef OPENSTUDIO_SPEECH
#include "net.h"
#endif

namespace tram::prep {
#ifndef OPENSTUDIO_SPEECH
QString beatsIn(Beats&, const Audio&, double, const std::function<void(double)>&, const std::atomic<bool>&) { return QStringLiteral("built without models"); }
#else
namespace {
constexpr int kRate = 22050, kFft = 1024, kHop = 441, kMel = 128, kFrames = 1500, kEdge = 6;  // what is near an edge of its 30 seconds is not to be trusted
using T = Net::T;
T attention(Net& n, const std::string& at, T x, T pos) {
  ggml_context* c = n.c;
  const int64_t size = 32, h = x->ne[0] / size, N = x->ne[1], B = x->ne[2];
  x = ggml_mul(c, ggml_rms_norm(c, x, 1e-12f), n.w(at + ".norm.gamma"));
  T qkv = ggml_reshape_4d(c, n.times(n.w(at + ".to_qkv.weight"), x), x->ne[0], 3, N, B);
  auto part = [&](size_t i) { return ggml_reshape_4d(c, ggml_cont(c, ggml_view_3d(c, qkv, x->ne[0], N, B, qkv->nb[2], qkv->nb[3], i * qkv->nb[1])), size, h, N, B); };
  auto turned = [&](size_t i) { return ggml_permute(c, ggml_rope(c, part(i), pos, int(size), GGML_ROPE_TYPE_NORMAL), 0, 2, 1, 3); };
  T a = n.attention(turned(0), turned(1), ggml_permute(c, part(2), 0, 2, 1, 3));
  T gate = ggml_sigmoid(c, n.linear(at + ".to_gates", x));
  a = ggml_mul(c, a, ggml_reshape_4d(c, gate, 1, h, N, B));
  return n.times(n.w(at + ".to_out.0.weight"), ggml_reshape_3d(c, a, size * h, N, B));
}
T block(Net& n, const std::string& attn, const std::string& ff, T x, T pos) {
  x = ggml_add(n.c, x, attention(n, attn, x, pos));
  T y = ggml_mul(n.c, ggml_rms_norm(n.c, x, 1e-12f), n.w(ff + ".net.0.gamma"));
  return ggml_add(n.c, x, n.linear(ff + ".net.4", ggml_gelu_erf(n.c, n.linear(ff + ".net.1", y))));
}
T conv(Net& n, const std::string& at, T x, int by) {  // (time, frequency, channels); shrinks the frequencies
  T b = n.w(at + ".bias");
  x = ggml_conv_2d(n.c, n.w(at + ".weight"), x, 1, by, 1, 0, 1, 1);
  return ggml_gelu_erf(n.c, ggml_add(n.c, x, ggml_reshape_3d(n.c, b, 1, 1, b->ne[0])));
}
std::vector<double> peaks(const std::vector<float>& v) {
  std::vector<double> out;
  int run = 0;
  for (int i = 0, n = int(v.size()); i < n; ++i) {
    if (v[size_t(i)] <= 0 || *std::max_element(v.begin() + std::max(0, i - 3), v.begin() + std::min(n, i + 4)) > v[size_t(i)]) continue;
    if (!out.empty() && i - out.back() <= 1) out.back() += (i - out.back()) / ++run; else { out.push_back(i); run = 1; }
  }
  return out;
}
}  // namespace

QString beatsIn(Beats& out, const Audio& x, double sr, const std::function<void(double)>& progress, const std::atomic<bool>& stop) {
  if (!modelReady(beatModel())) return QStringLiteral("no beat model");
  try {
    const Audio y = sr == kRate ? x : sonora::Resampler::convert(std::vector<std::vector<float>>{x}, sr, kRate)[0];
    const int len = int(y.size()), frames = 1 + len / kHop;
    if (len < kRate) return QStringLiteral("too short");
    Net n(fileOf(beatModel()), stop);
    const ggml_tensor* bank = ggml_get_tensor(n.weights, "aux.mel_filterbank");
    if (!bank || bank->type != GGML_TYPE_F32 || bank->ne[0] != kMel || bank->ne[1] != kFft / 2 + 1) return QStringLiteral("the model cannot be read");
    const float* mel = static_cast<const float*>(bank->data);
    std::vector<float> spec(size_t(frames) * kMel);
    const sonora::dsp::FFT fft(kFft);
    std::vector<float> re(kFft), im(kFft);
    for (int t = 0; t < frames; ++t) {
      for (int i = 0; i < kFft; ++i) {
        int s = std::abs(t * kHop - kFft / 2 + i);
        if (s >= len) s = 2 * (len - 1) - s;
        re[size_t(i)] = y[size_t(s)] * float(.5 - .5 * std::cos(2 * M_PI * i / kFft));
        im[size_t(i)] = 0;
      }
      fft.forward(re.data(), im.data());
      float* to = &spec[size_t(t) * kMel];
      for (int k = 0; k <= kFft / 2; ++k) { const float m = std::hypot(re[size_t(k)], im[size_t(k)]) / 32; for (int b = 0; b < kMel; ++b) to[b] += m * mel[k * kMel + b]; }
      for (int b = 0; b < kMel; ++b) to[b] = std::log1p(1000 * to[b]);
    }

    n.begin();  // always the same length: a short song ends in silence
    ggml_context* c = n.c;
    T in = n.input(GGML_TYPE_F32, kMel, kFrames), pos = n.input(GGML_TYPE_I32, kFrames);
    T h = ggml_add(c, ggml_mul(c, in, n.w("frontend.stem.bn1d.scale")), n.w("frontend.stem.bn1d.offset"));
    h = conv(n, "frontend.stem.conv2d", ggml_cont(c, ggml_transpose(c, h)), 4);
    for (int i = 0; i < 3; ++i) {
      const std::string b = "frontend.blocks." + std::to_string(i), p = b + ".partial.";
      h = ggml_cont(c, ggml_permute(c, h, 2, 1, 0, 3));  // (channels, frequency, time)
      h = block(n, p + "attnF", p + "ffF", h, ggml_view_1d(c, pos, h->ne[1], 0));
      h = ggml_cont(c, ggml_permute(c, h, 0, 2, 1, 3));  // (channels, time, frequency)
      h = block(n, p + "attnT", p + "ffT", h, pos);
      h = conv(n, b + ".conv2d", ggml_cont(c, ggml_permute(c, h, 2, 0, 1, 3)), 2);
    }
    h = ggml_cont(c, ggml_permute(c, h, 2, 0, 1, 3));    // (frequency, channels, time)
    h = n.linear("frontend.linear", ggml_reshape_2d(c, h, h->ne[0] * h->ne[1], kFrames));
    for (int i = 0; i < 6; ++i) { const std::string l = "transformer_blocks.layers." + std::to_string(i); h = block(n, l + ".0", l + ".1", h, pos); }
    h = n.linear("task_heads.beat_downbeat_lin", ggml_mul(c, ggml_rms_norm(c, h, 1e-12f), n.w("transformer_blocks.norm.gamma")));
    n.output(h);
    n.allocate();

    std::vector<float> beat(size_t(frames), -1000.f), one = beat, piece(size_t(kFrames) * kMel), got(size_t(kFrames) * 2);
    std::vector<int> places(kFrames);
    std::iota(places.begin(), places.end(), 0);
    constexpr int step = kFrames - 2 * kEdge;
    for (int from = -kEdge; from < frames - kEdge; from += step) {
      const int at = frames > step ? std::min(from, frames - kFrames + kEdge) : from;  // the last one ends with the song
      std::fill(piece.begin(), piece.end(), 0.f);
      for (int t = std::max(0, -at); t < kFrames && at + t < frames; ++t) std::copy_n(&spec[size_t(at + t) * kMel], kMel, &piece[size_t(t) * kMel]);
      ggml_backend_tensor_set(in, piece.data(), 0, ggml_nbytes(in));
      ggml_backend_tensor_set(pos, places.data(), 0, ggml_nbytes(pos));  // the memory of an input is used again inside the graph
      if (!n.run()) return QStringLiteral("stopped");
      ggml_backend_tensor_get(h, got.data(), 0, ggml_nbytes(h));
      for (int t = kEdge; t < kFrames - kEdge; ++t) if (const int i = at + t; i >= from + kEdge && i < frames) { one[size_t(i)] = got[size_t(t) * 2 + 1]; beat[size_t(i)] = got[size_t(t) * 2] + one[size_t(i)]; }
      if (progress) progress(std::min(1., double(from + step) / frames));
    }
    for (double p : peaks(beat)) out.sec.push_back(p * kHop / kRate);
    out.first.assign(out.sec.size(), false);
    if (!out.sec.empty()) for (double p : peaks(one)) {
      const double s = p * kHop / kRate;
      auto i = std::lower_bound(out.sec.begin(), out.sec.end(), s);
      if (i == out.sec.end() || (i != out.sec.begin() && s - i[-1] < *i - s)) --i;
      out.first[size_t(i - out.sec.begin())] = true;
    }
    return {};
  } catch (const std::exception& e) { return QString::fromUtf8(e.what()); }
}
#endif
}  // namespace tram::prep
