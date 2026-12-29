// A network in a gguf file and its graph, on the ggml that comes with whisper.cpp
#pragma once
#include <QByteArray>
#include <QThread>
#include <ggml-alloc.h>
#include <ggml-backend.h>
#include <ggml-cpu.h>
#include <ggml.h>
#include <gguf.h>
#include <algorithm>
#include <atomic>
#include <stdexcept>
#include <string>

namespace tram::prep {
struct Net {
  ggml_context *weights = nullptr, *c = nullptr;  // c: of the graph
  gguf_context* file = nullptr;
  ggml_backend_t cpu = nullptr;
  ggml_gallocr_t memory = nullptr;
  ggml_cgraph* graph = nullptr;
  using T = ggml_tensor*;
  Net(const QString& path, const std::atomic<bool>& stop) {
    ggml_log_set([](ggml_log_level, const char*, void*) {}, nullptr);
    file = gguf_init_from_file(path.toUtf8().constData(), {false, &weights});
    if (!file || !weights) { free(); throw std::runtime_error("the model cannot be read"); }
    cpu = ggml_backend_cpu_init();
    ggml_backend_cpu_set_n_threads(cpu, std::clamp(QThread::idealThreadCount() / 2, 1, 8));
    ggml_backend_cpu_set_abort_callback(cpu, [](void* s) { return static_cast<const std::atomic<bool>*>(s)->load(); }, const_cast<std::atomic<bool>*>(&stop));
  }
  ~Net() { free(); }
  Net(const Net&) = delete;
  Net& operator=(const Net&) = delete;
  void begin() {  // another graph
    if (memory) ggml_gallocr_free(memory);
    if (c) ggml_free(c);
    memory = nullptr;
    constexpr size_t kNodes = 8192;
    c = ggml_init({ggml_tensor_overhead() * kNodes + ggml_graph_overhead_custom(kNodes, false), nullptr, true});
    graph = ggml_new_graph_custom(c, kNodes, false);
  }
  T w(const std::string& name) {
    T t = ggml_get_tensor(weights, name.c_str());
    if (!t) throw std::runtime_error("the model has no " + name);
    return t->type == GGML_TYPE_F32 ? t : ggml_cast(c, t, GGML_TYPE_F32);
  }
  T input(ggml_type type, int64_t a, int64_t b = 1, int64_t d = 1) { T t = ggml_new_tensor_3d(c, type, a, b, d); ggml_set_input(t); return t; }
  void output(T t) { ggml_set_output(t); ggml_build_forward_expand(graph, t); }
  void allocate() {
    memory = ggml_gallocr_new(ggml_backend_cpu_buffer_type());
    if (!ggml_gallocr_alloc_graph(memory, graph)) throw std::runtime_error("not enough memory");
  }
  bool run() { return ggml_backend_graph_compute(cpu, graph) == GGML_STATUS_SUCCESS; }  // false: stopped

  // a matrix on the first dimension, whatever the others are
  T times(T m, T x) {
    T flat = ggml_reshape_2d(c, ggml_is_contiguous(x) ? x : ggml_cont(c, x), x->ne[0], x->ne[1] * x->ne[2] * x->ne[3]);
    return ggml_reshape_4d(c, ggml_mul_mat(c, m, flat), m->ne[1], x->ne[1], x->ne[2], x->ne[3]);
  }
  T linear(const std::string& n, T x) { return ggml_add(c, times(w(n + ".weight"), x), w(n + ".bias")); }
  T heads(T x, int64_t n) { return ggml_permute(c, ggml_reshape_4d(c, x, x->ne[0] / n, n, x->ne[1], x->ne[2]), 0, 2, 1, 3); }  // (size, places, heads, batch)
  T attention(T q, T k, T v) {  // what heads() gives; out: (size, heads, places, batch)
    T a = ggml_flash_attn_ext(c, q, k, v, nullptr, 1 / std::sqrt(float(q->ne[0])), 0, 0);
    ggml_prec_set_acc(a, GGML_PREC_F32);
    return a;
  }
 private:
  void free() {
    if (memory) ggml_gallocr_free(memory);
    if (c) ggml_free(c);
    if (cpu) ggml_backend_free(cpu);
    if (file) gguf_free(file);
    if (weights) ggml_free(weights);
  }
};
}  // namespace tram::prep
