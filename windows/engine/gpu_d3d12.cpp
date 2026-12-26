// Direct3D 12 compute backend.
#include "gpu.hpp"

#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <unordered_map>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {
constexpr UINT kSrv = 8, kUav = 8, kBuf = 8, kTable = kSrv + kUav, kHeap = kTable * 2048;
constexpr UINT64 kPage = 1 << 20;
// Windows resets a GPU that is busy for two seconds, so submit work in pieces.
constexpr UINT64 kPixelsPerSubmit = 8u << 20;

void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char b[128];
        std::snprintf(b, sizeof b, "%s failed (0x%08X)", what, unsigned(hr));
        throw std::runtime_error(b);
    }
}

struct DxTexture : GpuTexture { ComPtr<ID3D12Resource> res; D3D12_RESOURCE_STATES state; bool half = false; };
struct DxBuffer : GpuBuffer { ComPtr<ID3D12Resource> res; };

class D3D12Gpu : public Gpu {
public:
    D3D12Gpu(const std::string& dir, int adapter) : dir_(std::u8string(dir.begin(), dir.end())) {
        UINT flags = 0;
        if (std::getenv("KOMA_D3D_DEBUG")) {
            ComPtr<ID3D12Debug> dbg;
            check(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)), "D3D12 debug layer");
            dbg->EnableDebugLayer();
            flags = DXGI_CREATE_FACTORY_DEBUG;
        }
        ComPtr<IDXGIFactory6> factory;
        check(CreateDXGIFactory2(flags, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
        ComPtr<IDXGIAdapter1> a;
        DXGI_ADAPTER_DESC1 desc{};
        if (adapter == -2) {  // Microsoft's software device, useful for comparisons
            check(factory->EnumWarpAdapter(IID_PPV_ARGS(&a)), "EnumWarpAdapter");
            a->GetDesc1(&desc);
            check(D3D12CreateDevice(a.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev_)), "D3D12CreateDevice");
        } else {
            int n = 0;
            for (UINT i = 0; !dev_ && factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                                         IID_PPV_ARGS(&a)) == S_OK; ++i) {
                a->GetDesc1(&desc);
                if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
                if (adapter < 0 || adapter == n++)
                    D3D12CreateDevice(a.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&dev_));
            }
            if (!dev_) throw std::runtime_error("No GPU with Direct3D 12 feature level 12_0 was found");
        }
        char nm[256]{};
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, nm, sizeof nm - 1, nullptr, nullptr);
        name_ = nm;

        for (DXGI_FORMAT f : {DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT}) {
            D3D12_FEATURE_DATA_FORMAT_SUPPORT fs{f};
            check(dev_->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof fs), "CheckFeatureSupport");
            if (!(fs.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE) ||
                !(fs.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW))
                throw std::runtime_error("This GPU cannot filter or write the float textures Koma needs");
        }

        D3D12_COMMAND_QUEUE_DESC qd{D3D12_COMMAND_LIST_TYPE_COMPUTE};
        check(dev_->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue_)), "CreateCommandQueue");
        check(dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&alloc_)), "CreateCommandAllocator");
        check(dev_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE, alloc_.Get(), nullptr, IID_PPV_ARGS(&list_)), "CreateCommandList");
        check(dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "CreateFence");
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kHeap, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
        check(dev_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap_)), "CreateDescriptorHeap");
        inc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        root_signature();
        begin();
    }

    ~D3D12Gpu() override {
        if (queue_ && fence_ && SUCCEEDED(queue_->Signal(fence_.Get(), ++value_))) fence_->SetEventOnCompletion(value_, nullptr);
    }

    std::string name() const override { return name_; }

    Tex texture(uint32_t w, uint32_t h, Format f) override {
        return make(D3D12_RESOURCE_DIMENSION_TEXTURE2D, w, h, 1, f == Format::RGBA16F);
    }

    Tex volume(uint32_t n, const float* rgba) override {
        auto t = make(D3D12_RESOURCE_DIMENSION_TEXTURE3D, n, n, n, false);
        fill(*t, rgba, n);
        return t;
    }

    Buf buffer(const void* data, size_t bytes) override {
        auto b = std::make_shared<DxBuffer>();
        b->res = linear(D3D12_HEAP_TYPE_UPLOAD, std::max<UINT64>(bytes, 256));
        void* p;
        check(b->res->Map(0, nullptr, &p), "Map");
        std::memcpy(p, data, bytes);
        b->res->Unmap(0, nullptr);
        return b;
    }

    void upload(const Tex& t, const float* rgba, size_t stride) override { fill(static_cast<DxTexture&>(*t), rgba, stride); }

    void copy(const Tex& src, const Tex& dst) override {
        need(src, D3D12_RESOURCE_STATE_COPY_SOURCE);
        need(dst, D3D12_RESOURCE_STATE_COPY_DEST);
        flush_barriers();
        list_->CopyResource(static_cast<DxTexture&>(*dst).res.Get(), static_cast<DxTexture&>(*src).res.Get());
    }

    void dispatch(const char* kernel, const std::vector<Tex>& tex, const std::vector<Arg>& buf,
                  uint32_t w, uint32_t h) override {
        bind(kernel, tex, buf);
        list_->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
        pixels_ += UINT64(w) * h;
        if (pixels_ >= kPixelsPerSubmit) submit();
    }

    void histogram(const Tex& src, uint32_t* words) override {
        constexpr UINT64 bytes = kHistogramWords * 4;
        const std::vector<uint8_t> zero(bytes);
        auto clear = std::static_pointer_cast<DxBuffer>(buffer(zero.data(), bytes));
        auto bins = linear(D3D12_HEAP_TYPE_DEFAULT, bytes), result = linear(D3D12_HEAP_TYPE_READBACK, bytes);
        auto state = [&](D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            D3D12_RESOURCE_BARRIER b{};
            b.Transition = {bins.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
            list_->ResourceBarrier(1, &b);
        };
        // Buffers start in the common state and are promoted by their first use.
        list_->CopyBufferRegion(bins.Get(), 0, clear->res.Get(), 0, bytes);
        state(D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        const uint32_t size[4] = {src->width, src->height, 0, 0};
        bind("k_histogram_256", {src}, {&size, &size});
        list_->SetComputeRootUnorderedAccessView(1 + 2 * kBuf, bins->GetGPUVirtualAddress());
        list_->Dispatch((src->width + 15) / 16, (src->height + 15) / 16, 1);
        state(D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list_->CopyBufferRegion(result.Get(), 0, bins.Get(), 0, bytes);
        finish();
        void* p;
        check(result->Map(0, nullptr, &p), "Map");
        std::memcpy(words, p, bytes);
        result->Unmap(0, nullptr);
    }

    void finish() override {
        submit();
        wait();
        keep_tex_.clear();
        keep_buf_.clear();
        keep_res_.clear();
        allocs_.clear();
        page_ = 0;
        page_used_ = 0;
        heap_used_ = 0;
    }

    void readback(const Tex& t, float* out) override {
        auto& d = static_cast<DxTexture&>(*t);
        if (d.half) throw std::logic_error("readback of a half float texture");
        const UINT64 pitch = (UINT64(d.width) * 16 + 255) & ~255ull;
        auto res = linear(D3D12_HEAP_TYPE_READBACK, pitch * d.height);
        need(t, D3D12_RESOURCE_STATE_COPY_SOURCE);
        flush_barriers();
        D3D12_TEXTURE_COPY_LOCATION s{d.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, b = footprint(res.Get(), d, pitch);
        list_->CopyTextureRegion(&b, 0, 0, 0, &s, nullptr);
        finish();
        uint8_t* p;
        check(res->Map(0, nullptr, (void**)&p), "Map");
        for (uint32_t y = 0; y < d.height; ++y) std::memcpy(out + size_t(y) * d.width * 4, p + y * pitch, size_t(d.width) * 16);
        res->Unmap(0, nullptr);
    }

private:
    struct Shader { ComPtr<ID3D12PipelineState> pso; uint32_t writes = 0; };

    void bind(const char* kernel, const std::vector<Tex>& tex, const std::vector<Arg>& buf) {
        const Shader& sh = shader(kernel);
        if (heap_used_ + kTable > kHeap) finish();
        auto cpu = heap_->GetCPUDescriptorHandleForHeapStart();
        auto gpu = heap_->GetGPUDescriptorHandleForHeapStart();
        cpu.ptr += SIZE_T(heap_used_) * inc_;
        gpu.ptr += UINT64(heap_used_) * inc_;
        heap_used_ += kTable;
        UINT i = 0;
        for (const Tex& t : tex) {
            auto& d = static_cast<DxTexture&>(*t);
            const bool write = sh.writes >> i & 1;
            for (const Tex& o : tex)
                if (write && &o != &t && o == t) throw std::logic_error("texture bound for reading and writing");
            need(t, write ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            D3D12_CPU_DESCRIPTOR_HANDLE at = cpu;
            if (write) {
                at.ptr += SIZE_T(kSrv + i) * inc_;
                dev_->CreateUnorderedAccessView(d.res.Get(), nullptr, nullptr, at);
            } else {
                at.ptr += SIZE_T(i) * inc_;
                dev_->CreateShaderResourceView(d.res.Get(), nullptr, at);
            }
            ++i;
        }
        flush_barriers();
        list_->SetPipelineState(sh.pso.Get());
        list_->SetComputeRootDescriptorTable(0, gpu);
        i = 0;
        for (const Arg& a : buf) {
            D3D12_GPU_VIRTUAL_ADDRESS va;
            if (a.buffer) {
                va = static_cast<DxBuffer&>(*a.buffer).res->GetGPUVirtualAddress();
                keep_buf_.push_back(a.buffer);
            } else {
                va = push(a.bytes, a.size);
            }
            // Each argument is visible as b<i> and t<8+i>; the shader uses one of them.
            list_->SetComputeRootConstantBufferView(1 + i, va);
            list_->SetComputeRootShaderResourceView(1 + kBuf + i, va);
            ++i;
        }
    }

    static D3D12_TEXTURE_COPY_LOCATION footprint(ID3D12Resource* r, const DxTexture& t, UINT64 pitch) {
        D3D12_TEXTURE_COPY_LOCATION l{r, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        l.PlacedFootprint.Footprint = {DXGI_FORMAT_R32G32B32A32_FLOAT, t.width, t.height, t.depth, UINT(pitch)};
        return l;
    }

    ComPtr<ID3D12Resource> linear(D3D12_HEAP_TYPE type, UINT64 size) {
        D3D12_HEAP_PROPERTIES hp{type};
        D3D12_RESOURCE_DESC rd{D3D12_RESOURCE_DIMENSION_BUFFER, 0, size, 1, 1, 1, DXGI_FORMAT_UNKNOWN, {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
            type == D3D12_HEAP_TYPE_DEFAULT ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE};
        ComPtr<ID3D12Resource> r;
        check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, type == D3D12_HEAP_TYPE_UPLOAD
            ? D3D12_RESOURCE_STATE_GENERIC_READ : type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST
            : D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&r)), "Buffer allocation");
        return r;
    }

    std::shared_ptr<DxTexture> make(D3D12_RESOURCE_DIMENSION dim, uint32_t w, uint32_t h, uint32_t depth, bool half) {
        auto t = std::make_shared<DxTexture>();
        t->width = w;
        t->height = h;
        t->depth = depth;
        t->half = half;
        t->state = D3D12_RESOURCE_STATE_COMMON;
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC rd{dim, 0, w, h, UINT16(depth), 1, half ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R32G32B32A32_FLOAT,
            {1, 0}, D3D12_TEXTURE_LAYOUT_UNKNOWN, depth > 1 ? D3D12_RESOURCE_FLAG_NONE : D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
        check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, t->state, nullptr, IID_PPV_ARGS(&t->res)), "Texture allocation");
        return t;
    }

    void fill(DxTexture& t, const float* rgba, size_t stride) {
        const UINT64 pitch = (UINT64(t.width) * 16 + 255) & ~255ull;
        auto res = linear(D3D12_HEAP_TYPE_UPLOAD, pitch * t.height * t.depth);
        uint8_t* p;
        check(res->Map(0, nullptr, (void**)&p), "Map");
        for (size_t y = 0; y < size_t(t.height) * t.depth; ++y) std::memcpy(p + y * pitch, rgba + y * stride * 4, size_t(t.width) * 16);
        res->Unmap(0, nullptr);
        transition(t, D3D12_RESOURCE_STATE_COPY_DEST);
        flush_barriers();
        D3D12_TEXTURE_COPY_LOCATION d{t.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, s = footprint(res.Get(), t, pitch);
        list_->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
        keep_res_.push_back(res);
        keep_res_.push_back(t.res);
    }

    void need(const Tex& t, D3D12_RESOURCE_STATES s) {
        keep_tex_.push_back(t);
        transition(static_cast<DxTexture&>(*t), s);
    }

    void transition(DxTexture& t, D3D12_RESOURCE_STATES s) {
        D3D12_RESOURCE_BARRIER b{};
        if (t.state != s) {
            b.Transition = {t.res.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, t.state, s};
            t.state = s;
        } else if (s == D3D12_RESOURCE_STATE_UNORDERED_ACCESS) {
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            b.UAV.pResource = t.res.Get();
        } else {
            return;
        }
        barriers_.push_back(b);
    }

    void flush_barriers() {
        if (!barriers_.empty()) list_->ResourceBarrier(UINT(barriers_.size()), barriers_.data());
        barriers_.clear();
    }

    D3D12_GPU_VIRTUAL_ADDRESS push(const void* data, size_t size) {
        if (page_used_ + size > kPage) { ++page_; page_used_ = 0; }
        if (page_ == pages_.size()) {
            Page p{linear(D3D12_HEAP_TYPE_UPLOAD, kPage)};
            check(p.res->Map(0, nullptr, (void**)&p.data), "Map");
            pages_.push_back(p);
        }
        std::memcpy(pages_[page_].data + page_used_, data, size);
        auto va = pages_[page_].res->GetGPUVirtualAddress() + page_used_;
        page_used_ = (page_used_ + size + 255) & ~255ull;
        return va;
    }

    void begin() {
        ID3D12DescriptorHeap* h[] = {heap_.Get()};
        list_->SetDescriptorHeaps(1, h);
        list_->SetComputeRootSignature(root_.Get());
        pixels_ = 0;
    }

    void submit() {
        check(list_->Close(), "Command list");
        ID3D12CommandList* l[] = {list_.Get()};
        queue_->ExecuteCommandLists(1, l);
        allocs_.push_back(alloc_);
        alloc_.Reset();
        check(dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&alloc_)), "CreateCommandAllocator");
        check(list_->Reset(alloc_.Get(), nullptr), "Command list reset");
        begin();
    }

    void wait() {
        check(queue_->Signal(fence_.Get(), ++value_), "Signal");
        check(fence_->SetEventOnCompletion(value_, nullptr), "Fence wait");
        check(dev_->GetDeviceRemovedReason(), "GPU work");
    }

    void root_signature() {
        D3D12_DESCRIPTOR_RANGE r[] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, kSrv, 0, 0, 0},
                                      {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, kUav, 0, 0, kSrv}};
        D3D12_ROOT_PARAMETER p[2 + 2 * kBuf]{};
        p[0].DescriptorTable = {2, r};
        for (UINT i = 0; i < kBuf; ++i) {
            p[1 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            p[1 + i].Descriptor = {i, 0};
            p[1 + kBuf + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            p[1 + kBuf + i].Descriptor = {8 + i, 0};
        }
        p[1 + 2 * kBuf].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;  // histogram bins
        p[1 + 2 * kBuf].Descriptor = {kUav, 0};
        D3D12_STATIC_SAMPLER_DESC s{D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP, D3D12_TEXTURE_ADDRESS_MODE_CLAMP};
        s.MaxLOD = D3D12_FLOAT32_MAX;
        D3D12_ROOT_SIGNATURE_DESC d{UINT(std::size(p)), p, 1, &s};
        ComPtr<ID3DBlob> blob, err;
        check(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err), "Root signature");
        check(dev_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_)), "Root signature");
    }

    // "<name>.cso" is the bytecode; "writes.txt" lists which texture slots each kernel writes.
    const Shader& shader(const std::string& k) {
        auto it = shaders_.find(k);
        if (it != shaders_.end()) return it->second;
        if (writes_.empty()) {
            std::ifstream f(dir_ / "writes.txt");
            std::string n;
            uint32_t m;
            while (f >> n >> m) writes_[n] = m;
        }
        std::ifstream f(dir_ / (k + ".cso"), std::ios::binary);
        std::vector<char> code((std::istreambuf_iterator<char>(f)), {});
        auto w = writes_.find(k.substr(0, k.find('.')));
        if (code.empty() || w == writes_.end()) throw std::runtime_error("Missing shader " + k);
        Shader s;
        s.writes = w->second;
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{root_.Get(), {code.data(), code.size()}};
        check(dev_->CreateComputePipelineState(&d, IID_PPV_ARGS(&s.pso)), k.c_str());
        return shaders_[k] = s;
    }

    struct Page { ComPtr<ID3D12Resource> res; uint8_t* data = nullptr; };
    std::filesystem::path dir_;
    std::string name_;
    ComPtr<ID3D12Device> dev_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12CommandAllocator> alloc_;
    ComPtr<ID3D12GraphicsCommandList> list_;
    ComPtr<ID3D12Fence> fence_;
    ComPtr<ID3D12DescriptorHeap> heap_;
    ComPtr<ID3D12RootSignature> root_;
    UINT64 value_ = 0, page_used_ = 0, pixels_ = 0;
    UINT inc_ = 0, heap_used_ = 0;
    size_t page_ = 0;
    std::vector<Page> pages_;
    std::vector<D3D12_RESOURCE_BARRIER> barriers_;
    std::vector<Tex> keep_tex_;
    std::vector<Buf> keep_buf_;
    std::vector<ComPtr<ID3D12Resource>> keep_res_;
    std::vector<ComPtr<ID3D12CommandAllocator>> allocs_;
    std::unordered_map<std::string, Shader> shaders_;
    std::unordered_map<std::string, uint32_t> writes_;
};
}  // namespace

std::unique_ptr<Gpu> make_d3d12_gpu(const std::string& dir, int adapter) { return std::make_unique<D3D12Gpu>(dir, adapter); }
