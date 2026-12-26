// Lanczos-3 resampling of RGBA float frames, standing in for CILanczosScaleTransform and
// vImage high quality scaling. Shared by the app and koma-raw.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <thread>
#include <vector>

template<class F> void parallel_rows(size_t n, F f) {
    const unsigned count = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
    std::atomic<size_t> next{0};
    auto work = [&] { for (size_t a; (a = next.fetch_add(16)) < n;) for (size_t y = a; y < std::min(a + 16, n); ++y) f(y); };
    std::vector<std::thread> pool;
    for (unsigned i = 1; i < count && n > 32; ++i) pool.emplace_back(work);
    work();
    for (auto& t : pool) t.join();
}

struct LanczosAxis {
    std::vector<int> first; std::vector<float> weight; int taps;
    LanczosAxis(size_t from, size_t to, double scale) {
        const double wide = std::max(1.0, 1.0 / scale), support = 3 * wide, pi = 3.14159265358979323846;
        taps = int(std::ceil(support)) * 2 + 1;
        first.resize(to); weight.resize(to * taps);
        for (size_t i = 0; i < to; ++i) {
            const double at = (i + 0.5) / scale - 0.5;
            first[i] = int(std::floor(at)) - taps / 2;
            double sum = 0; float* w = &weight[i * taps];
            for (int k = 0; k < taps; ++k) {
                const double x = (first[i] + k - at) / wide;
                const double v = std::abs(x) < 1e-9 ? 1 : std::abs(x) >= 3 ? 0 : 3 * std::sin(pi * x) * std::sin(pi * x / 3) / (pi * pi * x * x);
                w[k] = float(v); sum += v;
            }
            for (int k = 0; k < taps; ++k) w[k] = float(w[k] / sum);
        }
        (void)from;
    }
};
inline std::vector<float> lanczos(const float* src, size_t w, size_t h, size_t nw, size_t nh, double sx, double sy) {
    LanczosAxis ax(w, nw, sx), ay(h, nh, sy);
    std::vector<float> mid(nw * h * 4), out(nw * nh * 4);
    parallel_rows(h, [&](size_t y) {
        for (size_t x = 0; x < nw; ++x) {
            float s[4]{}; const float* k = &ax.weight[x * ax.taps];
            for (int t = 0; t < ax.taps; ++t) {
                const float* p = src + (y * w + size_t(std::clamp<int>(ax.first[x] + t, 0, int(w) - 1))) * 4;
                for (int c = 0; c < 4; ++c) s[c] += p[c] * k[t];
            }
            std::copy(s, s + 4, &mid[(y * nw + x) * 4]);
        }
    });
    parallel_rows(nh, [&](size_t y) {
        float* o = &out[y * nw * 4]; const float* k = &ay.weight[y * ay.taps];
        for (int t = 0; t < ay.taps; ++t) {
            if (k[t] == 0) continue;
            const float* p = &mid[size_t(std::clamp<int>(ay.first[y] + t, 0, int(h) - 1)) * nw * 4];
            for (size_t i = 0; i < nw * 4; ++i) o[i] += p[i] * k[t];
        }
    });
    return out;
}
