// The engine host is written once against this interface. Two implementations:
// Direct3D 12 for real use and a double precision CPU reference for checking.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct GpuTexture { uint32_t width = 0, height = 0, depth = 1; virtual ~GpuTexture() = default; };
struct GpuBuffer { virtual ~GpuBuffer() = default; };
using Tex = std::shared_ptr<GpuTexture>;
using Buf = std::shared_ptr<GpuBuffer>;

enum class Format { RGBA32F, RGBA16F };

// One [[buffer(n)]] argument: a buffer or bytes copied at record time.
struct Arg {
    Buf buffer;
    const void* bytes = nullptr;
    size_t size = 0;
    Arg(const Buf& b) : buffer(b) {}
    Arg(const void* p, size_t n) : bytes(p), size(n) {}
    template<class T> Arg(const T* p) : bytes(p), size(sizeof(T)) {}
};

class Gpu {
public:
    virtual ~Gpu() = default;
    virtual std::string name() const = 0;
    virtual Tex texture(uint32_t w, uint32_t h, Format f = Format::RGBA32F) = 0;
    virtual Tex volume(uint32_t n, const float* rgba) = 0;
    virtual Buf buffer(const void* data, size_t bytes) = 0;
    // stride is in pixels of the source image
    virtual void upload(const Tex& t, const float* rgba, size_t stride) = 0;
    virtual void copy(const Tex& src, const Tex& dst) = 0;
    // `kernel` names the shader file: base name plus optional variant suffixes.
    virtual void dispatch(const char* kernel, const std::vector<Tex>& textures,
                          const std::vector<Arg>& buffers, uint32_t w, uint32_t h) = 0;
    // k_histogram_256: 256 bins each for R, G, B and luma, then shadow and highlight clip counts.
    // Submits like finish().
    static constexpr uint32_t kHistogramWords = 1026;
    virtual void histogram(const Tex& src, uint32_t* words) = 0;
    // Submit everything recorded and wait. Throws on device failure.
    virtual void finish() = 0;
    virtual void readback(const Tex& t, float* rgba) = 0;
};

std::unique_ptr<Gpu> make_d3d12_gpu(const std::string& shader_dir, int adapter);
std::unique_ptr<Gpu> make_cpu_gpu();
