#include "gpu.hpp"
#include "msl.hpp"

#include <atomic>
#include <functional>
#include <stdexcept>
#include <thread>
#include <unordered_map>

namespace msl {
float half_to_float(uint16_t h) {
    int e = h >> 10 & 31, m = h & 1023;
    double v = e == 0 ? std::ldexp(m, -24) : e == 31 ? (m ? NAN : INFINITY) : std::ldexp(m + 1024, e - 25);
    return float(h & 0x8000 ? -v : v);
}
uint16_t float_to_half(double v) {
    uint16_t s = std::signbit(v) ? 0x8000 : 0;
    v = std::fabs(v);
    if (std::isnan(v)) return s | 0x7e00;
    if (v >= 65520.0) return s | 0x7c00;
    if (v < std::ldexp(1, -14)) return s | uint16_t(std::nearbyint(std::ldexp(v, 24)));
    int e;
    std::frexp(v, &e);  // v = m * 2^e, m in [.5, 1)
    int m = int(std::nearbyint(std::ldexp(v, 11 - e)));  // 1024..2048
    return uint16_t(s + ((e + 13) << 10) + m);
}

namespace {
struct Tex2 : GpuTexture { texture2d t; };
struct Tex3 : GpuTexture { texture3d t; };
struct Bytes : GpuBuffer { std::vector<uint8_t> d; };

// Reads the packed 32-bit layout used by the GPU into double precision fields.
struct Reader {
    const uint8_t* p;
    size_t n, o = 0;
    template<class S, class D> void raw(D& v) {
        S s{};
        if (o + sizeof(S) <= n) std::memcpy(&s, p + o, sizeof(S));
        o += sizeof(S);
        v = D(s);
    }
    void get(uint& v) { raw<uint32_t>(v); }
    void get(int& v) { raw<int32_t>(v); }
    void get(real& v) { raw<float>(v); }
    void get(real3& v) { for (int i = 0; i < 3; ++i) raw<float>(v[i]); }
    void get(real4& v) { o = (o + 15) & ~size_t(15); for (int i = 0; i < 4; ++i) raw<float>(v[i]); }
    void get(uint2& v) { for (int i = 0; i < 2; ++i) raw<uint32_t>(v[i]); }
    void get(uint4& v) { for (int i = 0; i < 4; ++i) raw<uint32_t>(v[i]); }
    template<class T, size_t N> void get(T (&v)[N]) { for (T& e : v) get(e); }
};
template<class T> void load(T& p, Reader& r) { r.get(p); }

struct Args {
    std::string variant;
    std::vector<GpuTexture*> tex;
    std::vector<Reader> buf;
    uint32_t w, h;
    texture2d& t2d(int i) { return static_cast<Tex2*>(tex.at(i))->t; }
    texture3d& t3d(int i) { return static_cast<Tex3*>(tex.at(i))->t; }
    bool flag(const char* n) const {
        const char* key = !std::strcmp(n, "wide_gamut") ? ".wide" : !std::strcmp(n, "use_endura") ? ".endura"
                        : !std::strcmp(n, "night_grain") ? ".night" : ".density";
        return variant.find(key) != std::string::npos;
    }
    template<class T> T value(int i) { Reader r = buf.at(i); T v{}; load(v, r); return v; }
    template<class T> std::vector<T> array(int i) {
        Reader r = buf.at(i);
        std::vector<T> v;
        while (r.o < r.n) { v.emplace_back(); load(v.back(), r); }
        return v;
    }
    template<class F> void each(F f) {
        std::atomic<uint32_t> row{0};
        auto work = [&] { for (uint32_t y; (y = row++) < h;) for (uint32_t x = 0; x < w; ++x) f(uint2(x, y)); };
        std::vector<std::thread> pool;
        for (unsigned i = 1; i < std::max(2u, std::thread::hardware_concurrency() * 3 / 4); ++i) pool.emplace_back(work);
        work();
        for (auto& t : pool) t.join();
    }
};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4244 4305 4267 4101 4189 4100 4456 4838)
#endif
#include "cpu_kernels.inc"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

class CpuGpu : public Gpu {
public:
    std::string name() const override { return "CPU double precision reference"; }
    Tex texture(uint32_t w, uint32_t h, Format f) override {
        auto t = std::make_shared<Tex2>();
        t->width = t->t.w = w;
        t->height = t->t.h = h;
        t->t.half = f == Format::RGBA16F;
        t->t.d.assign(size_t(w) * h * 4, 0);
        return t;
    }
    Tex volume(uint32_t n, const float* v) override {
        auto t = std::make_shared<Tex3>();
        t->width = t->height = t->depth = t->t.n = n;
        t->t.d.assign(v, v + size_t(n) * n * n * 4);
        return t;
    }
    Buf buffer(const void* data, size_t bytes) override {
        auto b = std::make_shared<Bytes>();
        b->d.assign((const uint8_t*)data, (const uint8_t*)data + bytes);
        return b;
    }
    void upload(const Tex& t, const float* s, size_t stride) override {
        auto& d = static_cast<Tex2&>(*t).t;
        for (uint32_t y = 0; y < d.h; ++y) std::copy_n(s + y * stride * 4, d.w * 4, &d.d[size_t(y) * d.w * 4]);
    }
    void copy(const Tex& a, const Tex& b) override { static_cast<Tex2&>(*b).t.d = static_cast<Tex2&>(*a).t.d; }
    void dispatch(const char* kernel, const std::vector<Tex>& tex, const std::vector<Arg>& buf,
                  uint32_t w, uint32_t h) override {
        std::string k = kernel;
        size_t dot = k.find('.');
        Args a;
        a.variant = dot == std::string::npos ? "" : k.substr(dot);
        for (auto& t : tex) a.tex.push_back(t.get());
        for (auto& b : buf) {
            if (b.buffer) { auto& d = static_cast<Bytes&>(*b.buffer).d; a.buf.push_back({d.data(), d.size()}); }
            else a.buf.push_back({(const uint8_t*)b.bytes, b.size});
        }
        a.w = w;
        a.h = h;
        kernel_table.at(k.substr(0, dot))(a);
    }
    void histogram(const Tex& src, uint32_t* words) override {
        std::fill_n(words, kHistogramWords, 0u);
        histogram_256(static_cast<Tex2&>(*src).t, words);
    }
    void finish() override {}
    void readback(const Tex& t, float* d) override {
        auto& s = static_cast<Tex2&>(*t).t.d;
        for (size_t i = 0; i < s.size(); ++i) d[i] = float(s[i]);
    }
};
}  // namespace
}  // namespace msl

std::unique_ptr<Gpu> make_cpu_gpu() { return std::make_unique<msl::CpuGpu>(); }
