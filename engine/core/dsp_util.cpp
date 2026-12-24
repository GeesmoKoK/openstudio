#include "dsp_util.h"

namespace sonora {

static double besselI0(double x) {
  double s = 1, t = 1;
  for (int k = 1; k < 50; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; if (t < 1e-12 * s) break; }
  return s;
}

void Resampler::init(int nch, double inRate, double outRate, int halfTaps, int phases) {
  nch_ = nch; H_ = halfTaps; P_ = phases;
  step_ = inRate / outRate;
  double fc = std::min(1.0, outRate / inRate) * 0.95;
  const double beta = 9.0, i0b = besselI0(beta);
  table_.assign((size_t)H_ * P_ + 2, 0.f);
  for (size_t j = 0; j < table_.size(); ++j) {
    double d = (double)j / P_;
    if (d >= H_) { table_[j] = 0; continue; }
    double s = d == 0 ? 1.0 : std::sin(kPi * fc * d) / (kPi * fc * d);
    double r = d / H_;
    double w = besselI0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / i0b;
    table_[j] = (float)(fc * s * w);
  }
  reset();
}

void Resampler::reset() {
  buf_.assign(nch_, std::vector<float>((size_t)H_, 0.f));  // H zeros of history -> zero latency alignment
  pos_ = H_;
  inTotal_ = 0;
  outTotal_ = 0;
}

size_t Resampler::produce(float* const* out, size_t outCap) {
  size_t n = 0;
  size_t avail = buf_.empty() ? 0 : buf_[0].size();
  while (n < outCap) {
    long c = (long)std::floor(pos_);
    if (c + H_ >= (long)avail) break;
    double frac = pos_ - c;
    for (int ch = 0; ch < nch_; ++ch) {
      const float* x = buf_[ch].data();
      double acc = 0;
      for (int k = -H_ + 1; k <= H_; ++k) {
        double d = std::fabs(frac - k) * P_;
        size_t j = (size_t)d;
        double f = d - j;
        double h = table_[j] + (table_[j + 1] - table_[j]) * f;
        acc += h * x[c + k];
      }
      out[ch][n] = (float)acc;
    }
    ++n;
    pos_ += step_;
  }
  long drop = (long)std::floor(pos_) - H_;
  if (drop > 0) {
    for (auto& b : buf_) b.erase(b.begin(), b.begin() + std::min<long>(drop, (long)b.size()));
    pos_ -= drop;
  }
  outTotal_ += n;
  return n;
}

size_t Resampler::process(const float* const* in, size_t nIn, float* const* out, size_t outCap) {
  for (int ch = 0; ch < nch_; ++ch) buf_[ch].insert(buf_[ch].end(), in[ch], in[ch] + nIn);
  inTotal_ += nIn;
  return produce(out, outCap);
}

size_t Resampler::flush(float* const* out, size_t outCap) {
  size_t expected = (size_t)std::ceil(inTotal_ / step_);
  size_t want = expected > outTotal_ ? expected - (size_t)outTotal_ : 0;
  want = std::min(want, outCap);
  for (auto& b : buf_) b.insert(b.end(), (size_t)(H_ * 2 + want * step_ + 2), 0.f);
  return produce(out, want);
}

std::vector<std::vector<float>> Resampler::convert(const std::vector<std::vector<float>>& in, double inRate, double outRate) {
  int nch = (int)in.size();
  if (nch == 0) return {};
  size_t n = in[0].size();
  Resampler r(nch, inRate, outRate);
  size_t outN = (size_t)std::ceil(n * outRate / inRate) + 8;
  std::vector<std::vector<float>> out(nch, std::vector<float>(outN));
  std::vector<const float*> ip(nch);
  std::vector<float*> op(nch);
  for (int c = 0; c < nch; ++c) { ip[c] = in[c].data(); op[c] = out[c].data(); }
  size_t got = r.process(ip.data(), n, op.data(), outN);
  for (int c = 0; c < nch; ++c) op[c] += got;
  got += r.flush(op.data(), outN - got);
  for (auto& o : out) o.resize(got);
  return out;
}

}  // namespace sonora
