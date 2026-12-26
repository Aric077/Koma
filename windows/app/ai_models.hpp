// The three on-device models. See windows/ai for how the files are made.
#pragma once
#include "ai.hpp"
static id model_path(const id& root, const char* name) { return root->stringByAppendingPathComponent(S("models"))->stringByAppendingPathComponent(S(name)); }
static id program_root() { return NSBundle::mainBundle()->executablePath()->stringByDeletingLastPathComponent(); }
// Pixels as RGB planes with the mean and deviation all three models were trained with.
static std::vector<float> model_input(const std::vector<uint8_t>& rgbx, int n) {
    static const float avg[] = {.485f, .456f, .406f}, sd[] = {.229f, .224f, .225f}; std::vector<float> x(size_t(n) * n * 3);
    for (int c = 0; c < 3; ++c) for (int i = 0; i < n * n; ++i) x[size_t(c) * n * n + i] = (rgbx[size_t(i) * 4 + c] / 255.f - avg[c]) / sd[c];
    return x;
}
namespace KomaSelection {
using Plane = std::vector<float>;
static std::vector<uint8_t> rgb(CGImageRef image, int w, int h);
static Plane sky_scores(const Plane& input, const id& root, id* reason) {
    AiModel m = AiModel::open(model_path(root, "sky.onnx")->str, false); Plane out;
    if (!m.core) { *reason = S("天空模型未能载入，请重新安装 Koma。"); return {}; }
    if (!m.run(input, {1, 3, 320, 320}, out) || out.size() != 320 * 320) { *reason = S("天空识别失败，请重试。"); return {}; }
    return out;
}
// BiRefNet gives a soft foreground mask at 1024 x 1024; it needs about 3.6 GB while it runs, so it is not kept loaded.
static Plane foreground(CGImageRef image, int w, int h, id* reason) {
    constexpr int N = 1024; MEMORYSTATUSEX mem{sizeof mem}; GlobalMemoryStatusEx(&mem);
    if (mem.ullAvailPageFile < (5ull << 30)) { *reason = S("可用内存不足，请关闭其他程序后重试，或改用画笔。"); return {}; }
    auto px = rgb(image, N, N); Plane map; if (px.empty()) return {};
    { AiModel m = AiModel::open(model_path(program_root(), "subject.onnx")->str, false, false);
      if (!m.core || !m.run(model_input(px, N), {1, 3, N, N}, map) || map.size() != size_t(N) * N) { *reason = S("主体识别暂不可用，请重新安装 Koma 或改用画笔。"); return {}; } }
    for (float& v : map) v = 1 / (1 + std::exp(-v));
    Plane out(size_t(w) * h);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const float u = std::clamp((x + .5f) * N / w - .5f, 0.f, float(N - 1)), v = std::clamp((y + .5f) * N / h - .5f, 0.f, float(N - 1)); const int i = int(u), j = int(v), i2 = std::min(i + 1, N - 1), j2 = std::min(j + 1, N - 1);
        auto row = [&](int k) { return map[size_t(k) * N + i] * (1 - (u - i)) + map[size_t(k) * N + i2] * (u - i); };
        out[size_t(y) * w + x] = row(j) * (1 - (v - j)) + row(j2) * (v - j);
    }
    return out;
}
}
namespace KomaBurstCluster {
// DINOv2 describes the whole frame, scaled to 224 x 224; the first token is the image descriptor.
static std::vector<float> compute_feature_print(CGImageRef cg) {
    auto px = KomaSelection::rgb(cg, 224, 224); std::vector<float> out; AiModel m = AiModel::open(model_path(program_root(), "similar.onnx")->str, false);
    if (px.empty() || !m.core || !m.run(model_input(px, 224), {1, 3, 224, 224}, out) || out.size() < 384) return {};
    out.resize(384); double sum = 0; for (float v : out) sum += double(v) * v;
    for (float& v : out) v = float(v / std::sqrt(sum));
    return out;
}
static float feature_distance(const std::vector<float>& a, const std::vector<float>& b) { double s = 0; for (size_t i = 0; i < a.size(); ++i) s += (double(a[i]) - b[i]) * (double(a[i]) - b[i]); return float(std::sqrt(s)); }
}
