// A finished song taken apart with HTDemucs ("Hybrid Transformers for Music Source Separation", Rouard, Massa, Défossez, 2022).
// Two U-nets side by side, one over the spectrum and one over the wave, that look at each other in the middle.
// Channels are always the first dimension: that makes every convolution one product of matrices.
#include <cmath>
#include "dsp/src/base.h"
#include "models.h"
#ifdef OPENSTUDIO_SPEECH
#include "net.h"
#endif

namespace tram::prep {
#ifndef OPENSTUDIO_SPEECH
QString separate(std::vector<Stereo>&, const Stereo&, const std::function<void(double)>&, const std::atomic<bool>&) { return QStringLiteral("built without models"); }
#else
namespace {
constexpr int kLen = 343980, kFft = 4096, kHop = 1024, kBins = kFft / 2, kCols = (kLen + kHop - 1) / kHop, kLead = kHop / 2 * 3, kDim = 512, kSources = 4;  // 7.8 seconds at a time
using T = Net::T;
struct Demucs : Net {
  using Net::Net;
  T along(T x, int64_t from, int64_t n) { return ggml_view_3d(c, x, x->ne[0], n, x->ne[2], x->nb[1], x->nb[2], size_t(from) * x->nb[1]); }  // places of the second dimension
  T add(T x, const std::string& bias) { return ggml_add(c, x, w(bias)); }
  T gated(T x) {
    const int64_t n = x->ne[0] / 2;
    auto half = [&](size_t i) { return ggml_cont(c, ggml_view_3d(c, x, n, x->ne[1], x->ne[2], x->nb[1], x->nb[2], i * size_t(n) * x->nb[0])); };
    return ggml_mul(c, half(0), ggml_sigmoid(c, half(1)));
  }
  T kernel(const std::string& n, int64_t k) {  // (places, in, out) -> (in * places, out)
    T t = w(n);
    const int64_t in = ggml_nelements(t) / k / t->ne[ggml_n_dims(t) - 1], out = t->ne[ggml_n_dims(t) - 1];
    return ggml_reshape_2d(c, ggml_cont(c, ggml_permute(c, ggml_reshape_3d(c, t, k, in, out), 1, 0, 2, 3)), in * k, out);
  }
  T three(T x, int apart) {  // each place with its neighbours
    const int64_t n = x->ne[1];
    x = ggml_pad_ext(c, x, 0, 0, apart, apart, 0, 0, 0, 0);
    return ggml_concat(c, ggml_concat(c, along(x, 0, n), along(x, apart, n), 0), along(x, 2 * apart, n), 0);
  }
  T even(T x, const std::string& n) {  // over channels and time together
    T y = ggml_reshape_3d(c, ggml_norm(c, ggml_reshape_2d(c, x, x->ne[0] * x->ne[1], x->ne[2]), 1e-5f), x->ne[0], x->ne[1], x->ne[2]);
    return add(ggml_mul(c, y, w(n + ".weight")), n + ".bias");
  }
  T residual(T x, const std::string& at) {  // (channels, time, frequency)
    for (int i = 0; i < 2; ++i) {
      const std::string l = at + ".dconv.layers." + std::to_string(i) + '.';
      T y = add(times(kernel(l + "0.weight", 3), three(x, 1 << i)), l + "0.bias");
      y = add(times(kernel(l + "3.weight", 1), ggml_gelu_erf(c, even(y, l + "1"))), l + "3.bias");
      x = ggml_add(c, x, ggml_mul(c, gated(even(y, l + "4")), w(l + "6.scale")));
    }
    return x;
  }
  T swap(T x) { return ggml_cont(c, ggml_permute(c, x, 0, 2, 1, 3)); }
  // Kernel 8, step 4: blocks of four places, each with the next one. The second dimension is the one that shrinks.
  T encode(T x, const std::string& at, bool bands) {
    const int64_t n = (x->ne[1] + 3) / 4;
    x = ggml_pad_ext(c, x, 0, 0, 2, int(n * 4 - x->ne[1]) + 2, 0, 0, 0, 0);
    x = ggml_reshape_3d(c, x, x->ne[0] * 4, n + 1, x->ne[2]);
    x = ggml_gelu_erf(c, add(times(kernel(at + ".conv.weight", 8), ggml_concat(c, along(x, 0, n), along(x, 1, n), 0)), at + ".conv.bias"));
    if (bands) x = swap(x);
    x = residual(x, at);
    x = gated(add(times(kernel(at + ".rewrite.weight", 1), x), at + ".rewrite.bias"));
    return bands ? swap(x) : x;
  }
  T decode(T x, T skip, const std::string& at, bool bands, int64_t n, bool last) {
    x = ggml_add(c, x, skip);
    if (bands) {  // three by three: a row of bands after another
      T k = w(at + ".rewrite.weight"), near = ggml_pad_ext(c, three(swap(x), 1), 0, 0, 0, 0, 1, 1, 0, 0), sum = nullptr;
      const int64_t in = k->ne[2], out = k->ne[3];
      for (size_t row = 0; row < 3; ++row) {
        T m = ggml_reshape_2d(c, ggml_cont(c, ggml_permute(c, ggml_view_3d(c, k, 3, in, out, k->nb[2], k->nb[3], row * k->nb[1]), 1, 0, 2, 3)), in * 3, out);
        T y = times(m, ggml_view_3d(c, near, near->ne[0], near->ne[1], near->ne[2] - 2, near->nb[1], near->nb[2], row * near->nb[2]));
        sum = sum ? ggml_add(c, sum, y) : y;
      }
      x = sum;
    } else x = times(kernel(at + ".rewrite.weight", 3), three(x, 1));
    x = residual(gated(add(x, at + ".rewrite.bias")), at);
    if (bands) x = swap(x);
    // backwards: four places come from a block and from the one before
    T k = w(at + ".conv_tr.weight");
    const int64_t in = x->ne[0], out = ggml_nelements(k) / 8 / in, m = x->ne[1];
    k = ggml_cont(c, ggml_permute(c, ggml_reshape_3d(c, k, 8, out, in), 2, 1, 0, 3));
    auto part = [&](size_t i) { return ggml_view_3d(c, k, in, out, 4, k->nb[1], k->nb[2], i * 4 * k->nb[2]); };
    k = ggml_reshape_2d(c, ggml_concat(c, part(1), part(0), 0), in * 2, out * 4);
    x = ggml_pad_ext(c, x, 0, 0, 1, 1, 0, 0, 0, 0);
    x = times(k, ggml_concat(c, along(x, 0, m + 1), along(x, 1, m + 1), 0));
    x = ggml_cont(c, along(ggml_reshape_3d(c, x, out, (m + 1) * 4, x->ne[2]), 2, n));
    x = add(x, at + ".conv_tr.bias");
    return last ? x : ggml_gelu_erf(c, x);
  }
  T norm(T x, const std::string& n) { return add(ggml_mul(c, ggml_norm(c, x, 1e-5f), w(n + ".weight")), n + ".bias"); }
  T look(T x, T other, const std::string& at) {  // null: at itself
    const std::string a = at + (other ? ".cross_attn" : ".self_attn");
    T q = norm(x, at + ".norm1"), from = other ? norm(other, at + ".norm2") : q, m = w(a + ".in_proj_weight"), b = w(a + ".in_proj_bias");
    auto part = [&](T y, size_t i) { return heads(ggml_add(c, ggml_mul_mat(c, ggml_view_2d(c, m, kDim, kDim, m->nb[1], i * kDim * m->nb[1]), y), ggml_view_1d(c, b, kDim, i * kDim * b->nb[0])), 8); };
    T y = linear(a + ".out_proj", ggml_reshape_2d(c, attention(part(q, 0), part(from, 1), part(from, 2)), kDim, x->ne[1]));
    x = ggml_add(c, x, ggml_mul(c, y, w(at + ".gamma_1.scale")));
    y = linear(at + ".linear2", ggml_gelu_erf(c, linear(at + ".linear1", norm(x, at + (other ? ".norm3" : ".norm2")))));
    return even(ggml_add(c, x, ggml_mul(c, y, w(at + ".gamma_2.scale"))), at + ".norm_out");
  }
  T resize(T x, const std::string& n) { return add(times(kernel(n + ".weight", 1), x), n + ".bias"); }

  T bands, wave, placeBands, placeWave, outBands, outWave;
  void build() {
    begin();
    bands = input(GGML_TYPE_F32, 4, kBins, kCols);  // (real and imaginary of each side, frequency, time)
    wave = input(GGML_TYPE_F32, 2, kLen);
    T x = bands, y = wave, skips[4], skipsT[4];
    int64_t sizes[4], sizesT[4];
    auto name = [](const char* n, int i) { return n + std::to_string(i); };
    for (int i = 0; i < 4; ++i) {
      sizes[i] = x->ne[1]; sizesT[i] = y->ne[1];
      x = encode(x, name("encoder.", i), true);
      if (!i) x = ggml_add(c, x, ggml_scale(c, w("freq_emb.embedding.weight"), 2));  // ten times 0.2
      y = encode(y, name("tencoder.", i), false);
      skips[i] = x; skipsT[i] = y;
    }
    const int64_t f = x->ne[1], chans = x->ne[0];
    const std::string t = "crosstransformer.";
    placeBands = input(GGML_TYPE_F32, kDim, f * kCols);
    placeWave = input(GGML_TYPE_F32, kDim, y->ne[1]);
    x = ggml_add(c, norm(resize(ggml_reshape_2d(c, x, chans, f * kCols), "channel_upsampler"), t + "norm_in"), placeBands);
    y = ggml_add(c, norm(resize(y, "channel_upsampler_t"), t + "norm_in_t"), placeWave);
    for (int i = 0; i < 5; ++i) {
      T was = x;
      x = look(x, i % 2 ? y : nullptr, name((t + "layers.").c_str(), i));
      y = look(y, i % 2 ? was : nullptr, name((t + "layers_t.").c_str(), i));
    }
    x = ggml_reshape_3d(c, resize(x, "channel_downsampler"), chans, f, kCols);
    y = resize(y, "channel_downsampler_t");
    for (int i = 0; i < 4; ++i) {
      x = decode(x, skips[3 - i], name("decoder.", i), true, sizes[3 - i], i == 3);
      y = decode(y, skipsT[3 - i], name("tdecoder.", i), false, sizesT[3 - i], i == 3);
    }
    output(outBands = x);
    output(outWave = y);
    allocate();
  }
  std::vector<float> pb, pw;
  void places() {
    if (pb.empty()) {
      const int f = int(placeBands->ne[1]) / kCols, half = kDim / 2;
      pb.resize(size_t(ggml_nelements(placeBands))); pw.resize(size_t(ggml_nelements(placeWave)));
      for (int t = 0; t < kCols; ++t) for (int b = 0; b < f; ++b) for (int i = 0; i < half; i += 2) {
        const double by = std::pow(1e4, -double(i) / half);
        float* p = &pb[size_t(t * f + b) * kDim + size_t(i)];
        p[0] = float(std::sin(t * by)); p[1] = float(std::cos(t * by)); p[half] = float(std::sin(b * by)); p[half + 1] = float(std::cos(b * by));
      }
      for (int t = 0; t < int(placeWave->ne[1]); ++t) for (int i = 0; i < half; ++i) {
        const double a = t * std::pow(1e4, -double(i) / (half - 1));
        pw[size_t(t) * kDim + size_t(i)] = float(std::cos(a)); pw[size_t(t) * kDim + size_t(half + i)] = float(std::sin(a));
      }
    }
    ggml_backend_tensor_set(placeBands, pb.data(), 0, ggml_nbytes(placeBands));
    ggml_backend_tensor_set(placeWave, pw.data(), 0, ggml_nbytes(placeWave));
  }
};
// takes out the mean and the size of what is there
std::pair<float, float> level(std::vector<float>& v) {
  double m = 0, s = 0;
  for (float x : v) m += x;
  m /= double(v.size());
  for (float x : v) s += (x - m) * (x - m);
  s = std::sqrt(s / double(v.size()));
  for (float& x : v) x = float((x - m) / (s + 1e-5));
  return {float(m), float(s)};
}
int mirrored(int i, int n) { i = std::abs(i); return i < n ? i : 2 * n - 2 - i; }
}  // namespace

QString separate(std::vector<Stereo>& out, const Stereo& song, const std::function<void(double)>& progress, const std::atomic<bool>& stop) {
  if (!modelReady(stemModel())) return QStringLiteral("no separation model");
  if (song.size() != 2 || song[0].empty()) return QStringLiteral("nothing to separate");
  try {
    Demucs net(fileOf(stemModel()), stop);
    net.build();
    const int total = int(song[0].size()), step = kLen / 4 * 3;
    out.assign(kSources, Stereo(2, std::vector<float>(size_t(total))));
    std::vector<float> sum(static_cast<size_t>(total)), wave(size_t(kLen) * 2), spec(size_t(4) * kBins * kCols), gotW(size_t(kLen) * 2 * kSources), gotS(spec.size() * kSources), window(kFft), re(kFft), im(kFft);
    const sonora::dsp::FFT fft(kFft);
    for (int i = 0; i < kFft; ++i) window[size_t(i)] = float(.5 - .5 * std::cos(2 * M_PI * i / kFft));
    // Column t of the spectrum is centred on sample t * hop + hop / 2 of the piece
    auto start = [](int t) { return (t + 2) * kHop - kLead - kFft / 2; };
    std::vector<float> under(static_cast<size_t>(kLen) + 2 * kFft);  // the windows that lie over each sample, with the two empty columns on each side
    for (int t = -2; t < kCols + 2; ++t) for (int i = 0; i < kFft; ++i) if (const int s = start(t) + i + kFft; s >= 0 && s < int(under.size())) under[size_t(s)] += window[size_t(i)] * window[size_t(i)];
    for (int from = 0; from < total; from += step) {
      const int n = std::min(kLen, total - from);
      auto in = [&](int side, int i) { return i < n ? song[size_t(side)][size_t(from + i)] : 0.f; };
      for (int i = 0; i < kLen; ++i) for (int s = 0; s < 2; ++s) wave[size_t(i * 2 + s)] = in(s, i);
      for (int s = 0; s < 2; ++s) for (int t = 0; t < kCols; ++t) {
        for (int i = 0; i < kFft; ++i) { re[size_t(i)] = in(s, mirrored(start(t) + i, kLen)) * window[size_t(i)] / 64; im[size_t(i)] = 0; }
        fft.forward(re.data(), im.data());
        for (int b = 0; b < kBins; ++b) { float* p = &spec[size_t((t * kBins + b) * 4 + s * 2)]; p[0] = re[size_t(b)]; p[1] = im[size_t(b)]; }
      }
      const auto [ms, ss] = level(spec);
      const auto [mw, sw] = level(wave);
      ggml_backend_tensor_set(net.bands, spec.data(), 0, ggml_nbytes(net.bands));
      ggml_backend_tensor_set(net.wave, wave.data(), 0, ggml_nbytes(net.wave));
      net.places();
      if (!net.run()) return QStringLiteral("stopped");
      ggml_backend_tensor_get(net.outBands, gotS.data(), 0, ggml_nbytes(net.outBands));
      ggml_backend_tensor_get(net.outWave, gotW.data(), 0, ggml_nbytes(net.outWave));
      auto weight = [](int i) { return float(std::min(i + 1, kLen - i)) / (kLen / 2); };  // pieces fade into each other
      for (int i = 0; i < n; ++i) sum[size_t(from + i)] += weight(i);
      for (int k = 0; k < kSources; ++k) for (int s = 0; s < 2; ++s) {
        auto& to = out[size_t(k)][size_t(s)];
        for (int i = 0; i < n; ++i) to[size_t(from + i)] += weight(i) * (gotW[size_t(i * 2 * kSources + k * 2 + s)] * sw + mw);
        for (int t = 0; t < kCols; ++t) {
          re[kBins] = im[kBins] = 0;
          for (int b = 0; b < kBins; ++b) { const float* p = &gotS[size_t(t * kBins + b) * 4 * kSources + size_t(k * 4 + s * 2)]; re[size_t(b)] = p[0] * ss + ms; im[size_t(b)] = p[1] * ss + ms; }
          im[0] = 0;
          for (int b = 1; b < kBins; ++b) { re[size_t(kFft - b)] = re[size_t(b)]; im[size_t(kFft - b)] = -im[size_t(b)]; }
          fft.inverse(re.data(), im.data());
          for (int i = 0; i < kFft; ++i) if (const int at = start(t) + i; at >= 0 && at < n) to[size_t(from + at)] += weight(at) * re[size_t(i)] * 64 * window[size_t(i)] / std::max(under[size_t(at + kFft)], 1e-8f);
        }
      }
      if (progress) progress(std::min(1., double(from + step) / total));
    }
    for (Stereo& k : out) for (auto& side : k) for (size_t i = 0; i < side.size(); ++i) side[i] /= sum[i];
    return {};
  } catch (const std::exception& e) { return QString::fromUtf8(e.what()); }
}
#endif
}  // namespace tram::prep
