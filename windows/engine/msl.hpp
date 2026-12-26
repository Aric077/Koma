// Small subset of the Metal standard library in double precision, enough to run
// the generated kernels on the CPU as a slow, accurate reference.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace msl {
using real = double;
using uint = uint32_t;
using uchar = uint8_t;
constexpr double M_PI_F = 3.14159265358979323846f;

template<class T> struct V2; template<class T> struct V3; template<class T> struct V4;

#define MSL_OPS(V, N) \
    T& operator[](size_t i) { return (&x)[i]; } \
    const T& operator[](size_t i) const { return (&x)[i]; } \
    V(T s) { for (int i = 0; i < N; ++i) (&x)[i] = s; } \
    template<class U> explicit V(const V<U>& o) { for (int i = 0; i < N; ++i) (&x)[i] = T(o[i]); } \
    V operator-() const { V r; for (int i = 0; i < N; ++i) r[i] = -(*this)[i]; return r; } \
    V<bool> operator!() const { V<bool> r; for (int i = 0; i < N; ++i) r[i] = !(*this)[i]; return r; } \
    MSL_BIN(V, N, +) MSL_BIN(V, N, -) MSL_BIN(V, N, *) MSL_BIN(V, N, /) \
    MSL_CMP(V, N, <) MSL_CMP(V, N, >) MSL_CMP(V, N, <=) MSL_CMP(V, N, >=) \
    friend V max(const V& a, const V& b) { V r; for (int i = 0; i < N; ++i) r[i] = a[i] < b[i] ? b[i] : a[i]; return r; } \
    friend V min(const V& a, const V& b) { V r; for (int i = 0; i < N; ++i) r[i] = b[i] < a[i] ? b[i] : a[i]; return r; } \
    friend V clamp(const V& a, const V& lo, const V& hi) { return min(max(a, lo), hi); } \
    friend V mix(const V& a, const V& b, const V& t) { return a + (b - a) * t; } \
    friend V fma(const V& a, const V& b, const V& c) { return a * b + c; } \
    friend V select(const V& a, const V& b, const V<bool>& c) { V r; for (int i = 0; i < N; ++i) r[i] = c[i] ? b[i] : a[i]; return r; } \
    friend T dot(const V& a, const V& b) { T s = 0; for (int i = 0; i < N; ++i) s += a[i] * b[i]; return s; } \
    friend T length(const V& a) { return std::sqrt(dot(a, a)); } \
    friend V<bool> isfinite(const V& a) { V<bool> r; for (int i = 0; i < N; ++i) r[i] = std::isfinite(a[i]); return r; } \
    friend V pow(const V& a, const V& b) { V r; for (int i = 0; i < N; ++i) r[i] = std::pow(a[i], b[i]); return r; } \
    MSL_FN(V, N, abs, std::fabs(v)) MSL_FN(V, N, exp, std::exp(v)) MSL_FN(V, N, exp2, std::exp2(v)) \
    MSL_FN(V, N, log, std::log(v)) MSL_FN(V, N, log10, std::log10(v)) MSL_FN(V, N, floor, std::floor(v)) \
    MSL_FN(V, N, sin, std::sin(v)) MSL_FN(V, N, cos, std::cos(v)) MSL_FN(V, N, fabs, std::fabs(v)) \
    MSL_FN(V, N, fract, v - std::floor(v)) \
    friend V saturate(const V& a) { return clamp(a, V(T(0)), V(T(1))); } \
    friend T distance(const V& a, const V& b) { return length(a - b); } \
    friend V smoothstep(const V& a, const V& b, const V& v) { V t = saturate((v - a) / (b - a)); return t * t * (V(T(3)) - t * V(T(2))); } \
    MSL_FN(V, N, sign, T(v > 0) - T(v < 0)) MSL_FN(V, N, sqrt, std::sqrt(v))
#define MSL_BIN(V, N, op) \
    friend V operator op(const V& a, const V& b) { V r; for (int i = 0; i < N; ++i) r[i] = a[i] op b[i]; return r; } \
    V& operator op##=(const V& b) { for (int i = 0; i < N; ++i) (*this)[i] op##= b[i]; return *this; }
#define MSL_CMP(V, N, op) \
    friend V<bool> operator op(const V& a, const V& b) { V<bool> r; for (int i = 0; i < N; ++i) r[i] = a[i] op b[i]; return r; }
#define MSL_FN(V, N, name, expr) \
    friend V name(const V& a) { V r; for (int i = 0; i < N; ++i) { T v = a[i]; r[i] = T(expr); } return r; }

template<class T> struct V2 {
    union { T x, r; }; union { T y, g; };
    V2() : x(), y() {}
    V2(T a, T b) : x(a), y(b) {}
    MSL_OPS(V2, 2)
};
template<class T> struct V3 {
    union { T x, r; }; union { T y, g; }; union { T z, b; };
    V3() : x(), y(), z() {}
    V3(T a, T c, T d) : x(a), y(c), z(d) {}
    V3(T a, const V2<T>& v) : x(a), y(v.x), z(v.y) {}
    V2<T> yz() const { return {y, z}; }
    V2<T> xy() const { return {x, y}; }
    V3 xyz() const { return *this; }
    V3 xxx() const { return {x, x, x}; }
    V3 yyy() const { return {y, y, y}; }
    V3 zzz() const { return {z, z, z}; }
    void set_yz(const V2<T>& v) { y = v.x; z = v.y; }
    MSL_OPS(V3, 3)
};
template<class T> struct V4 {
    union { T x, r; }; union { T y, g; }; union { T z, b; }; union { T w, a; };
    V4() : x(), y(), z(), w() {}
    V4(T p, T q, T s, T t) : x(p), y(q), z(s), w(t) {}
    V4(const V3<T>& v, T t) : x(v.x), y(v.y), z(v.z), w(t) {}
    V3<T> xyz() const { return {x, y, z}; }
    V3<T> rgb() const { return {x, y, z}; }
    V2<T> xy() const { return {x, y}; }
    MSL_OPS(V4, 4)
};

using real2 = V2<real>; using real3 = V3<real>; using real4 = V4<real>;
using uint2 = V2<uint>; using uint3 = V3<uint>; using uint4 = V4<uint>;
using int2 = V2<int>;

inline uint3 operator>>(const uint3& a, uint n) { return {a.x >> n, a.y >> n, a.z >> n}; }
inline uint3& operator^=(uint3& a, const uint3& b) { a.x ^= b.x; a.y ^= b.y; a.z ^= b.z; return a; }
template<class V> bool all(const V& v) { return v[0] && v[1] && v[2]; }

#define MSL_SCALAR(name) inline double name(double v) { return std::name(v); }
MSL_SCALAR(exp) MSL_SCALAR(exp2) MSL_SCALAR(log) MSL_SCALAR(log2) MSL_SCALAR(log10) MSL_SCALAR(sqrt)
MSL_SCALAR(sin) MSL_SCALAR(cos) MSL_SCALAR(floor) MSL_SCALAR(round) MSL_SCALAR(fabs)
inline double abs(double v) { return std::fabs(v); }
inline double pow(double a, double b) { return std::pow(a, b); }
inline double atan2(double a, double b) { return std::atan2(a, b); }
inline double fract(double v) { return v - std::floor(v); }
inline double max3(double a, double b, double c) { return std::max(a, std::max(b, c)); }
inline double min3(double a, double b, double c) { return std::min(a, std::min(b, c)); }
inline double rsqrt(double v) { return 1.0 / std::sqrt(v); }
inline double sign(double v) { return double(v > 0) - double(v < 0); }
inline bool isfinite(double v) { return std::isfinite(v); }
inline double max(double a, double b) { return a < b ? b : a; }
inline double min(double a, double b) { return b < a ? b : a; }
inline int max(int a, int b) { return a < b ? b : a; }
inline int min(int a, int b) { return b < a ? b : a; }
inline uint max(uint a, uint b) { return a < b ? b : a; }
inline uint min(uint a, uint b) { return b < a ? b : a; }
inline double clamp(double v, double lo, double hi) { return min(max(v, lo), hi); }
inline double saturate(double v) { return clamp(v, 0, 1); }
inline double mix(double a, double b, double t) { return a + (b - a) * t; }
inline double smoothstep(double a, double b, double v) {
    double t = clamp((v - a) / (b - a), 0, 1);
    return t * t * (3 - 2 * t);
}

using atomic_uint = uint;  // each thread group runs on one thread
constexpr int memory_order_relaxed = 0;
inline void atomic_store_explicit(uint* p, uint v, int) { *p = v; }
inline uint atomic_load_explicit(const uint* p, int) { return *p; }
inline void atomic_fetch_add_explicit(uint* p, uint v, int) { *p += v; }

struct sampler { bool pixel; };

uint16_t float_to_half(double v);  // nearest even
float half_to_float(uint16_t h);

struct texture2d {
    uint w = 0, h = 0;
    bool half = false;
    std::vector<double> d;
    uint get_width() const { return w; }
    uint get_height() const { return h; }
    real4 read(uint2 p) const {
        if (p.x >= w || p.y >= h) return {};
        const double* s = &d[(size_t(p.y) * w + p.x) * 4];
        return {s[0], s[1], s[2], s[3]};
    }
    void write(const real4& v, uint2 p) const {
        if (p.x >= w || p.y >= h) return;
        double* s = const_cast<double*>(&d[(size_t(p.y) * w + p.x) * 4]);
        for (int c = 0; c < 4; ++c) s[c] = half ? half_to_float(float_to_half(v[c])) : v[c];
    }
    real4 sample(sampler s, real2 p) const {
        double x = p.x * (s.pixel ? 1 : w) - 0.5, y = p.y * (s.pixel ? 1 : h) - 0.5;
        double fx = std::floor(x), fy = std::floor(y);
        auto at = [&](double i, double j) {
            return read({uint(std::clamp(i, 0., w - 1.)), uint(std::clamp(j, 0., h - 1.))});
        };
        return mix(mix(at(fx, fy), at(fx + 1, fy), x - fx), mix(at(fx, fy + 1), at(fx + 1, fy + 1), x - fx), y - fy);
    }
};

struct texture3d {
    uint n = 0;
    std::vector<double> d;
    real4 sample(sampler, real3 p) const {
        double c[3], f[3];
        for (int i = 0; i < 3; ++i) { c[i] = p[i] * n - 0.5; f[i] = std::floor(c[i]); c[i] -= f[i]; }
        real4 r;
        for (int k = 0; k < 8; ++k) {
            size_t idx = 0;
            double w = 1;
            for (int i = 2; i >= 0; --i) {
                int o = k >> i & 1;
                idx = idx * n + size_t(std::clamp(f[i] + o, 0., n - 1.));
                w *= o ? c[i] : 1 - c[i];
            }
            for (int j = 0; j < 4; ++j) r[j] += w * d[idx * 4 + j];
        }
        return r;
    }
};
}  // namespace msl
