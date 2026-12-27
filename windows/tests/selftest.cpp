// Runs on another PC without any tools: renders fixed cases on every GPU, compares them with stored results and measures
// speed. Writes a short text report without names, paths or pictures.
//   koma-selftest.exe            koma-selftest.exe --make <file>   (stores the results of this PC)
#include "chromafilm_metal.h"
#include <windows.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <shellapi.h>
#include <cstdarg>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <wrl/client.h>
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
struct Image { uint32_t w = 0, h = 0; std::vector<float> d; };
static std::string text;
static void say(const char* f, ...) { char b[1024]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); fputs(b, stdout); fflush(stdout); text += b; }
static bool photo(const fs::path& path, Image& im) {
    std::ifstream f(path, std::ios::binary); f >> im.w >> im.h; f.get(); std::vector<uint8_t> px(size_t(im.w) * im.h * 3); f.read(reinterpret_cast<char*>(px.data()), std::streamsize(px.size())); if (!f) return false;
    im.d.resize(size_t(im.w) * im.h * 4, 1.f); for (size_t i = 0; i < size_t(im.w) * im.h; ++i) for (size_t c = 0; c < 3; ++c) { const double v = px[i * 3 + c] / 255.; im.d[i * 4 + c] = float(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4)); } return true;
}
static Image resize(const Image& a, uint32_t w, uint32_t h) {
    Image r{w, h, std::vector<float>(size_t(w) * h * 4)};
    for (uint32_t y = 0; y < h; ++y) { const float v = std::clamp((y + .5f) * a.h / h - .5f, 0.f, a.h - 1.001f); const uint32_t j = uint32_t(v); for (uint32_t x = 0; x < w; ++x) { const float u = std::clamp((x + .5f) * a.w / w - .5f, 0.f, a.w - 1.001f); const uint32_t i = uint32_t(u); auto* p = &a.d[(size_t(j) * a.w + i) * 4]; const float fu = u - i, fv = v - j;
        for (size_t c = 0; c < 4; ++c) r.d[(size_t(y) * w + x) * 4 + c] = (p[c] * (1 - fu) + p[4 + c] * fu) * (1 - fv) + (p[size_t(a.w) * 4 + c] * (1 - fu) + p[size_t(a.w) * 4 + 4 + c] * fu) * fv; } }
    return r;
}
static bool render(CFEngineRef e, const Image& m, int mode, int grain, std::vector<uint8_t>& out) {
    CFDevelopOptions d{}; d.format_width_mm = 36.f; d.crop_fraction = 1.f; d.enable_grain = grain; d.seed = 202;
    CFDarkroomOptions k{}; k.output_mode = mode; CFGradingOptions g; cf_grading_init_default(&g); out.resize(size_t(m.w) * m.h * 4);
    return !cf_engine_render_packed_ex(e, m.d.data(), m.w, m.h, 1024, &d, &k, &g, CF_COLOR_SPACE_SRGB, out.data(), 8, out.size());
}
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8); wchar_t me[4096]; GetModuleFileNameW(nullptr, me, 4096); const fs::path home = fs::path(me).parent_path(), tests = home / "selftest", app = fs::exists(home / "shaders") ? home : home / "Koma";
    std::vector<UINT> seen; const bool make = argc > 2 && !wcscmp(argv[1], L"--make"); (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Image room, street, full; std::vector<std::string> recipes; if (!photo(tests / "room.rgb8", room) || !photo(tests / "street.rgb8", street) || !photo(tests / "full.rgb8", full)) { puts("test files are missing"); return 2; }
    { std::ifstream f(tests / "recipes.txt"); std::string s; while (f >> s) recipes.push_back(s); }
    const Image half = resize(street, street.w / 2, street.h / 2); std::ifstream in(tests / "reference.bin", std::ios::binary); std::ofstream ref; if (make) ref.open(argv[2], std::ios::binary);
    say("Koma 自检报告\n");
    using V = LONG(WINAPI*)(OSVERSIONINFOW*); OSVERSIONINFOW os{sizeof os}; if (auto f = V(GetProcAddress(GetModuleHandleW(L"ntdll"), "RtlGetVersion"))) f(&os); MEMORYSTATUSEX mem{sizeof mem}; GlobalMemoryStatusEx(&mem); SYSTEM_INFO si; GetSystemInfo(&si);
    say("Windows %lu.%lu.%lu，内存 %.0f GB，%lu 线程\n", os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber, mem.ullTotalPhys / 1073741824., si.dwNumberOfProcessors);
    wchar_t v[64]{}; DWORD n = sizeof v; RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}", L"pv", RRF_RT_REG_SZ, nullptr, v, &n); say("WebView2：%ls\n", v[0] ? v : L"没有找到");
    MFStartup(MF_VERSION); MFT_REGISTER_TYPE_INFO want{MFMediaType_Video, MFVideoFormat_HEVC};
    for (auto [flag, name] : {std::pair{UINT32(MFT_ENUM_FLAG_HARDWARE), "显卡"}, std::pair{UINT32(MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT), "系统扩展"}}) { IMFActivate** a = nullptr; UINT32 c = 0; MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flag, nullptr, &want, &a, &c); say("HEIC 编码器（%s）：%s\n", name, c ? "有" : "没有"); for (UINT32 i = 0; i < c; ++i) a[i]->Release(); CoTaskMemFree(a); }
    ComPtr<IDXGIFactory6> factory; CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)); int index = 0, tested = 0; bool good = true; std::vector<std::vector<uint8_t>> stored;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> a; if (factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&a)) != S_OK) break; DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d); if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        if (std::find(seen.begin(), seen.end(), d.DeviceId) != seen.end()) { ++index; continue; } seen.push_back(d.DeviceId);      // a virtual display shows the same GPU twice
        LARGE_INTEGER drv{}; a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &drv); say("\n显卡：%ls，显存 %.1f GB，驱动 %u.%u.%u.%u\n", d.Description, d.DedicatedVideoMemory / 1073741824., HIWORD(drv.HighPart), LOWORD(drv.HighPart), HIWORD(drv.LowPart), LOWORD(drv.LowPart));
        char err[512] = ""; CFEngineRef e = cf_engine_create(((app / "shaders").string() + "|" + std::to_string(index++)).c_str(), (app / "recipes" / "v1").string().c_str(), err, sizeof err); if (!e) { say("  无法使用：%s\n", err); good = false; continue; }
        ++tested; cf_engine_set_source(e, CF_RENDER_VERSION, 0.f); double sum = 0; size_t count = 0, over = 0, at = 0; int worst = 0; std::string where; bool failed = false;
        for (auto& r : recipes) for (int c = 0; c < 3 && !failed; ++c) {      // scan, print, scan with grain
            std::vector<uint8_t> o; if (cf_engine_load_recipe(e, r.c_str(), err, sizeof err) || !render(e, half, c == 1, c == 2, o)) { say("  渲染失败：%s %s\n", r.c_str(), err); failed = true; break; }
            std::vector<uint8_t> rgb; for (size_t k = 0; k < o.size(); ++k) if (k % 4 < 3) rgb.push_back(o[k]); if (make) { ref.write(reinterpret_cast<char*>(rgb.data()), std::streamsize(rgb.size())); continue; }
            if (at == stored.size()) { stored.emplace_back(rgb.size()); in.read(reinterpret_cast<char*>(stored.back().data()), std::streamsize(rgb.size())); }
            auto& s = stored[at++]; for (size_t k = 0; k < rgb.size(); ++k) { const int x = std::abs(rgb[k] - s[k]); sum += x; ++count; over += x > 1; if (x > worst) { worst = x; where = r + (c == 2 ? " 颗粒" : c ? " 相纸" : " 扫描"); } }
        }
        if (make) return 0;
        const bool same = !failed && count && sum / count < .05 && double(over) / count < .001; good = good && same;
        if (count) say("  %zu 组画面与参考结果相比：平均差 %.4f，差超过 1 级的占 %.4f%%，最大差 %d 级（%s）→ %s\n", at, sum / count, 100. * over / count, worst, where.c_str(), same ? "一致" : "有差异");
        if (!failed) { const Image big = resize(full, 6000, 4000); cf_engine_load_recipe(e, "portra400_documentary", err, sizeof err); std::vector<uint8_t> o; for (int k = 0; k < 2; ++k) { const auto t = std::chrono::steady_clock::now(); const bool ok = render(e, big, 0, 1, o); say("  2400 万像素全尺寸冲印第 %d 次：%.1f 秒%s\n", k + 1, std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(), ok ? "" : "，失败"); good = good && ok; } }
        cf_engine_destroy(e);
    }
    say("\n结论：%s\n", !tested ? "没有可用的 DirectX 12 显卡" : good ? "全部通过" : "有项目没有通过，请把这份报告发回");
    std::ofstream(home / L"自检报告.txt", std::ios::binary) << "\xEF\xBB\xBF" << text; return good && tested ? 0 : 1;
}
