#include "image_io.hpp"
#include "heif.hpp"
#undef self
#undef __attribute__
#include "../../platform/common/koma_color_space.hpp"
#include "resample.hpp"
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

const char* const kKomaVersion = "1.0.0-win5";
id NSBundle::infoDictionary() const { static const id d = dict({{S("CFBundleDisplayName"), S("Koma")}, {S("CFBundleShortVersionString"), S(kKomaVersion)}, {S("CFBundleVersion"), S("5")}}); return d; }
id NSBundle::executablePath() const { std::wstring p(32768, 0); p.resize(GetModuleFileNameW(nullptr, p.data(), DWORD(p.size()))); return S(utf8(p))->url(S(utf8(p)))->URLByResolvingSymlinksInPath()->path(); }

namespace {
struct Mapped {
    HANDLE file = INVALID_HANDLE_VALUE, map = nullptr; const uint8_t* p = nullptr; size_t n = 0;
    explicit Mapped(const std::string& path) {
        file = CreateFileW(wide(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        LARGE_INTEGER size{};
        if (file == INVALID_HANDLE_VALUE || !GetFileSizeEx(file, &size) || !size.QuadPart) return;
        map = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (map) p = static_cast<const uint8_t*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0));
        if (p) n = size_t(size.QuadPart);
    }
    ~Mapped() { if (p) UnmapViewOfFile(p); if (map) CloseHandle(map); if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
};

struct TiffReader {
    const uint8_t* p; size_t n, base; bool big; Exif& out; std::set<uint32_t> seen;
    uint32_t get(size_t at, int bytes) const {
        uint32_t v = 0;
        if (at + bytes > n) return 0;
        for (int i = 0; i < bytes; ++i) v |= uint32_t(p[at + i]) << 8 * (big ? bytes - 1 - i : i);
        return v;
    }
    static int unit(int type) { static const int s[] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4}; return type > 0 && type < 14 ? s[type] : 0; }
    void directory(uint32_t at, std::map<uint16_t, ExifTag>& dir, bool image, int depth = 0) {
        for (; at && at + 2 <= n && seen.insert(at).second && depth < 6; ++depth) {
            const uint32_t count = get(at, 2);
            if (count > 2000 || at + 2 + size_t(count) * 12 > n) return;
            std::map<uint16_t, ExifTag> here;
            for (uint32_t i = 0; i < count; ++i) {
                const size_t e = at + 2 + size_t(i) * 12;
                ExifTag t{uint16_t(get(e + 2, 2)), get(e + 4, 4), {}};
                const size_t each = unit(t.type), bytes = each * t.count;
                if (!each || t.count > 1 << 20) continue;
                const size_t from = bytes <= 4 ? e + 8 : get(e + 8, 4);
                if (from + bytes > n) continue;
                t.data.assign(reinterpret_cast<const char*>(p + from), bytes);
                const size_t word = t.type == 5 || t.type == 10 ? 4 : each;
                if (big && word > 1) for (size_t j = 0; j + word <= bytes; j += word) std::reverse(&t.data[j], &t.data[j] + word);
                here.emplace(uint16_t(get(e, 2)), std::move(t));
            }
            auto value = [&](int tag, size_t i = 0) -> uint32_t {
                auto f = here.find(uint16_t(tag));
                if (f == here.end() || i >= f->second.count || (f->second.type != 3 && f->second.type != 4 && f->second.type != 13)) return 0;
                return f->second.type == 3 ? reinterpret_cast<const uint16_t*>(f->second.data.data())[i] : reinterpret_cast<const uint32_t*>(f->second.data.data())[i];
            };
            if (image) {
                const int w = int(value(0x100)), h = int(value(0x101));
                if (int64_t(w) * h > int64_t(out.width) * out.height) { out.width = w; out.height = h; }
                size_t off = value(0x201), len = value(0x202);
                if (!off && here.count(0x111) && here[0x111].count == 1) { off = value(0x111); len = value(0x117); }
                if (off && len > 100 && off + len <= n && p[off] == 0xff && p[off + 1] == 0xd8) out.jpegs.push_back({base + off, len});
                if (uint32_t e = value(0x8769)) directory(e, out.photo, false);
                if (uint32_t g = value(0x8825)) directory(g, out.gps, false);
                if (here.count(0x14a)) for (uint32_t i = 0; i < std::min(here[0x14a].count, 8u); ++i) { std::map<uint16_t, ExifTag> sub; directory(value(0x14a, i), sub, true, 5); }
            }
            dir.insert(here.begin(), here.end());   // the first directory wins
            at = image ? get(at + 2 + size_t(count) * 12, 4) : 0;
        }
    }
};
void parse_tiff(const uint8_t* p, size_t n, size_t base, Exif& out) {
    if (n < 8 || (memcmp(p, "II", 2) && memcmp(p, "MM", 2))) return;
    TiffReader r{p, n, base, p[0] == 'M', out};
    r.directory(r.get(4, 4), out.image, true);
}
uint32_t be(const uint8_t* p, int n) { uint32_t v = 0; while (n--) v = v << 8 | *p++; return v; }
void parse_jpeg(const uint8_t* p, size_t n, size_t base, Exif& out) {
    for (size_t at = 2; at + 9 < n && p[at] == 0xff;) {
        const int m = p[at + 1]; const size_t len = be(p + at + 2, 2);
        if (m == 0xff) { ++at; continue; }
        if (m == 0xda || len < 2 || at + 2 + len > n) break;
        if (m == 0xe1 && len > 14 && !memcmp(p + at + 4, "Exif\0", 6)) parse_tiff(p + at + 10, len - 8, base + at + 10, out);
        if (m >= 0xc0 && m <= 0xcf && m != 0xc4 && m != 0xc8 && m != 0xcc) { out.height = int(be(p + at + 5, 2)); out.width = int(be(p + at + 7, 2)); }
        at += 2 + len;
    }
}
const uint8_t* find(const uint8_t* p, size_t n, const char* key, size_t k) {
    auto e = p + n; auto i = std::search(p, e, key, key + k); return i == e ? nullptr : i;
}

ComPtr<IWICImagingFactory> wic() {
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IWICImagingFactory> f;
    (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    return f;
}

// Curves and matrix from the file's own values to linear sRGB primaries.
struct Source { std::vector<float> curve[3]; koma::Mat3 to; };
Source source_color(const std::string& icc, int exifSpace, size_t levels) {
    using namespace koma;
    Source s; IccMatrixTrcProfile profile;
    const bool custom = !icc.empty() && parse_icc_matrix_trc(reinterpret_cast<const uint8_t*>(icc.data()), icc.size(), profile) && profile.valid && !profile.isLutBased;
    const ColorSpace cs = exifSpace == 2 ? ColorSpace::AdobeRGB : ColorSpace::SRGB;
    const IccTrcCurve* trc[] = {&profile.rTrc, &profile.gTrc, &profile.bTrc};
    for (int c = 0; c < 3; ++c) {
        s.curve[c].resize(levels);
        for (size_t i = 0; i < levels; ++i) { const float v = float(i) / float(levels - 1); s.curve[c][i] = custom ? trc[c]->eval_eotf(v) : eotf_channel(cs, v); }
    }
    s.to = custom ? xyz_d65_to_rgb(ColorSpace::SRGB).mul(bradford_icc_d50_to_d65()).mul(profile.rgbToXyzD50) : rgb_to_rgb_matrix(cs, ColorSpace::SRGB);
    if (!custom && cs == ColorSpace::SRGB) s.to = Mat3::identity();
    return s;
}

struct Frame { std::vector<float> px; size_t w = 0, h = 0; };
bool turned(int o) { return o >= 5; }
// `edge` 0 keeps every pixel. `rough` lets the decoder itself shrink first, for thumbnails.
bool decode(IWICBitmapDecoder* decoder, int orientation, uint32_t edge, bool rough, Frame& out, bool allowMetaOrientation = false) {
    auto f = wic(); ComPtr<IWICBitmapFrameDecode> frame; UINT w = 0, h = 0;
    if (!f || !decoder || FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h || uint64_t(w) * h > 150000000) return false;
    (void)allowMetaOrientation;
    std::string icc; int exifSpace = 1; UINT found = 0;
    if (SUCCEEDED(frame->GetColorContexts(0, nullptr, &found)) && found) {
        std::vector<ComPtr<IWICColorContext>> c(found); std::vector<IWICColorContext*> raw;
        for (auto& x : c) { f->CreateColorContext(&x); raw.push_back(x.Get()); }
        if (SUCCEEDED(frame->GetColorContexts(found, raw.data(), &found))) for (auto& x : c) {
            WICColorContextType t{}; UINT n = 0;
            if (FAILED(x->GetType(&t))) continue;
            if (t == WICColorContextProfile && icc.empty() && SUCCEEDED(x->GetProfileBytes(0, nullptr, &n)) && n) { icc.resize(n); x->GetProfileBytes(n, reinterpret_cast<BYTE*>(icc.data()), &n); }
            if (t == WICColorContextExifColorSpace) { UINT v = 0; if (SUCCEEDED(x->GetExifColorSpace(&v))) exifSpace = int(v); }
        }
    }
    ComPtr<IWICBitmapSource> src = frame;
    const uint32_t longest = std::max(w, h);
    if (rough && edge && longest > edge * 2) {
        ComPtr<IWICBitmapScaler> s; const double k = edge * 2.0 / longest;
        if (SUCCEEDED(f->CreateBitmapScaler(&s)) && SUCCEEDED(s->Initialize(src.Get(), std::max(1u, UINT(std::lround(w * k))), std::max(1u, UINT(std::lround(h * k))), WICBitmapInterpolationModeFant))) { src = s; s->GetSize(&w, &h); }
    }
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(f->CreateFormatConverter(&conv)) || FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat64bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
    std::vector<uint16_t> px(size_t(w) * h * 4);
    const UINT band = std::max(1u, 0x40000000u / (w * 8));
    for (UINT y = 0; y < h; y += band) {
        WICRect r{0, INT(y), INT(w), INT(std::min(band, h - y))};
        if (FAILED(conv->CopyPixels(&r, w * 8, UINT(size_t(r.Height) * w * 8), reinterpret_cast<BYTE*>(&px[size_t(y) * w * 4])))) return false;
    }
    const Source color = source_color(icc, exifSpace, 65536);
    const int o = orientation; const bool swap = turned(o);
    const size_t W = swap ? h : w, H = swap ? w : h;
    out.px.resize(W * H * 4);
    parallel_rows(H, [&](size_t y) {
        for (size_t x = 0; x < W; ++x) {
            size_t u = swap ? y : x, v = swap ? x : y;               // 5 is a plain transpose
            if (o == 2 || o == 3 || o == 7 || o == 8) u = w - 1 - u;
            if (o == 3 || o == 4 || o == 6 || o == 7) v = h - 1 - v;
            const uint16_t* s = &px[(v * w + u) * 4]; float* d = &out.px[(y * W + x) * 4];
            const koma::Vec3 c = color.to.mul(koma::Vec3{color.curve[0][s[0]], color.curve[1][s[1]], color.curve[2][s[2]]}) * (s[3] / 65535.f);
            d[0] = c.x; d[1] = c.y; d[2] = c.z; d[3] = 1;
        }
    });
    out.w = W; out.h = H;
    if (edge && std::max(W, H) > edge) {
        const double k = double(edge) / std::max(W, H);
        const size_t nw = size_t(std::ceil(W * k - 1e-6)), nh = size_t(std::ceil(H * k - 1e-6));
        out.px = lanczos(out.px.data(), W, H, nw, nh, k, k); out.w = nw; out.h = nh;
        for (size_t i = 3; i < out.px.size(); i += 4) out.px[i] = 1;
    }
    return true;
}
bool decode_memory(const uint8_t* p, size_t n, int orientation, uint32_t edge, bool rough, Frame& out) {
    auto f = wic(); ComPtr<IWICStream> s; ComPtr<IWICBitmapDecoder> d;
    return f && SUCCEEDED(f->CreateStream(&s)) && SUCCEEDED(s->InitializeFromMemory(const_cast<BYTE*>(p), DWORD(n))) &&
        SUCCEEDED(f->CreateDecoderFromStream(s.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &d)) && decode(d.Get(), orientation, edge, rough, out);
}
bool decode_file(const std::string& path, uint32_t edge, bool rough, Frame& out) {
    auto f = wic(); ComPtr<IWICBitmapDecoder> d;
    if (!f || FAILED(f->CreateDecoderFromFilename(wide(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d))) return false;
    GUID c{}; d->GetContainerFormat(&c);   // HEIF files are already upright when decoded
    return decode(d.Get(), c == GUID_ContainerFormatHeif ? 1 : read_exif(path).orientation(), edge, rough, out);
}
std::string extension(const std::string& path) { return S(path)->pathExtension()->lowercaseString()->str; }
bool raw_extension(const std::string& e) {
    static const std::set<std::string> s{"arw", "dng", "cr2", "cr3", "nef", "raf", "rw2", "orf", "pef", "srw", "mrw"};
    return s.count(e) > 0;
}

// Plain version 2 profiles are read correctly by every Windows and web colour engine.
std::string make_icc(ColorName space) {
    using namespace koma;
    static const struct { ColorSpace cs; const char* name; } kinds[] = {{ColorSpace::SRGB, "sRGB"}, {ColorSpace::DisplayP3, "Display P3"},
        {ColorSpace::AdobeRGB, "Compatible with Adobe RGB (1998)"}, {ColorSpace::ProPhotoRGB, "ProPhoto RGB (ROMM)"}};
    const auto [cs, name] = kinds[space];
    auto u32 = [](uint32_t v) { return std::string{char(v >> 24), char(v >> 16), char(v >> 8), char(v)}; };
    auto xyz = [&](float x, float y, float z) { std::string s = "XYZ "; s += u32(0); for (float v : {x, y, z}) s += u32(uint32_t(int32_t(std::lround(v * 65536.0)))); return s; };
    const std::string title = name;
    std::string desc = "desc" + u32(0) + u32(uint32_t(title.size() + 1)) + title + std::string(1 + 78, '\0');
    std::string curve = "curv" + u32(0);
    if (cs == ColorSpace::AdobeRGB) curve += u32(1) + std::string("\x02\x33", 2);
    else { curve += u32(4096); for (int i = 0; i < 4096; ++i) { int v = int(std::lround(std::clamp(eotf_channel(cs, i / 4095.f), 0.f, 1.f) * 65535)); curve += char(v >> 8); curve += char(v); } }
    const Mat3 m = cs == ColorSpace::ProPhotoRGB ? rgb_to_xyz_d50_prophoto() : bradford_d65_to_icc_d50().mul(rgb_to_xyz_d65(cs));
    std::pair<const char*, std::string> tags[] = {{"desc", desc}, {"cprt", "text" + u32(0) + std::string("No copyright, use freely") + '\0'}, {"wtpt", xyz(.9642f, 1, .8249f)},
        {"rXYZ", xyz(m.m[0], m.m[3], m.m[6])}, {"gXYZ", xyz(m.m[1], m.m[4], m.m[7])}, {"bXYZ", xyz(m.m[2], m.m[5], m.m[8])}, {"rTRC", curve}, {"gTRC", {}}, {"bTRC", {}}};
    std::string table = u32(9), body; uint32_t at = 128 + 4 + 9 * 12, last = 0, size = 0;
    for (auto& [sig, data] : tags) {
        if (!data.empty()) { last = at + uint32_t(body.size()); size = uint32_t(data.size()); body += data; body.resize((body.size() + 3) & ~size_t(3)); }
        table += sig + u32(last) + u32(size);
    }
    std::string head = u32(at + uint32_t(body.size())) + u32(0) + u32(0x02400000) + "mntrRGB XYZ " + std::string("\x07\xea\0\1\0\1\0\0\0\0\0\0", 12) + "acspMSFT" + u32(0) + u32(0) + u32(0) + u32(0) + u32(0) + u32(0);
    head += u32(0xf6d6) + u32(0x10000) + u32(0xd32d);
    head.resize(128);
    return head + table + body;
}
const std::string& icc_profile(ColorName n) { static const std::string all[] = {make_icc(kCGColorSpaceSRGB), make_icc(kCGColorSpaceDisplayP3), make_icc(kCGColorSpaceAdobeRGB1998), make_icc(kCGColorSpaceROMMRGB)}; return all[n]; }

template<class T> void put(std::string& s, T v) { s.append(reinterpret_cast<const char*>(&v), sizeof v); }
// Directories inside `s`, whose first byte is file offset 0. Returns the offset of the main one.
using Tags = std::map<uint16_t, ExifTag>;
uint32_t write_directory(std::string& s, const Tags& tags) {
    std::map<uint16_t, uint32_t> where;
    for (auto& [tag, t] : tags) if (t.data.size() > 4) { s.resize((s.size() + 1) & ~size_t(1)); where[tag] = uint32_t(s.size()); s += t.data; }
    s.resize((s.size() + 1) & ~size_t(1));
    const uint32_t at = uint32_t(s.size());
    put(s, uint16_t(tags.size()));
    for (auto& [tag, t] : tags) {
        put(s, tag); put(s, t.type); put(s, t.count);
        if (t.data.size() > 4) put(s, where[tag]); else { std::string v = t.data; v.resize(4); s += v; }
    }
    put(s, uint32_t(0));
    return at;
}
template<class T> ExifTag tag(uint16_t type, std::initializer_list<T> v) { ExifTag t{type, uint32_t(v.size()), {}}; for (T x : v) put(t.data, x); return t; }
ExifTag ascii(const std::string& s) { return {2, uint32_t(s.size() + 1), s + '\0'}; }

uint32_t crc32(const std::string& s) { uint32_t c = ~0u; for (unsigned char b : s) { c ^= b; for (int i = 0; i < 8; ++i) c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0); } return ~c; }

id wic_encode(const uint8_t* bgr, uint32_t w, uint32_t h, REFGUID container, float quality, ColorName space) {
    auto f = wic(); ComPtr<IStream> mem; ComPtr<IWICBitmapEncoder> enc; ComPtr<IWICBitmapFrameEncode> frame; ComPtr<IPropertyBag2> bag; ComPtr<IWICColorContext> cc;
    if (!f || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &mem)) || FAILED(f->CreateEncoder(container, nullptr, &enc)) || FAILED(enc->Initialize(mem.Get(), WICBitmapEncoderNoCache)) || FAILED(enc->CreateNewFrame(&frame, &bag))) return nullptr;
    if (container == GUID_ContainerFormatJpeg) {
        PROPBAG2 o[2]{}; VARIANT v[2]{};
        o[0].pstrName = const_cast<LPOLESTR>(L"ImageQuality"); v[0].vt = VT_R4; v[0].fltVal = quality;
        o[1].pstrName = const_cast<LPOLESTR>(L"JpegYCrCbSubsampling"); v[1].vt = VT_UI1; v[1].bVal = quality >= .9f ? WICJpegYCrCbSubsampling444 : WICJpegYCrCbSubsampling420;
        bag->Write(2, o, v);
    }
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR; const std::string& icc = icc_profile(space);
    if (FAILED(frame->Initialize(bag.Get())) || FAILED(frame->SetSize(w, h)) || FAILED(frame->SetPixelFormat(&fmt)) || fmt != GUID_WICPixelFormat24bppBGR ||
        FAILED(f->CreateColorContext(&cc)) || FAILED(cc->InitializeFromMemory(reinterpret_cast<const BYTE*>(icc.data()), UINT(icc.size())))) return nullptr;
    IWICColorContext* list[] = {cc.Get()};
    if (FAILED(frame->SetColorContexts(1, list))) return nullptr;
    frame->SetResolution(72, 72);
    for (UINT y = 0; y < h; y += 256) { const UINT n = std::min(256u, h - y); if (FAILED(frame->WritePixels(n, w * 3, n * w * 3, const_cast<BYTE*>(bgr + size_t(y) * w * 3)))) return nullptr; }
    if (FAILED(frame->Commit()) || FAILED(enc->Commit())) return nullptr;
    STATSTG st{}; HGLOBAL g = nullptr;
    if (FAILED(mem->Stat(&st, STATFLAG_NONAME)) || FAILED(GetHGlobalFromStream(mem.Get(), &g))) return nullptr;
    std::string out(static_cast<const char*>(GlobalLock(g)), size_t(st.cbSize.QuadPart)); GlobalUnlock(g);
    return make_data(std::move(out));
}
}

std::string Exif::text(bool p, uint16_t t) const {
    auto& d = p ? photo : image; auto i = d.find(t);
    if (i == d.end() || i->second.type != 2) return {};
    std::string s = i->second.data.c_str();
    return S(s)->stringByTrimmingCharactersInSet(0)->str;
}
double Exif::number(bool p, uint16_t t) const {
    auto& d = p ? photo : image; auto i = d.find(t);
    if (i == d.end() || i->second.data.empty()) return 0;
    const char* b = i->second.data.data();
    auto at = [&]<class T>(T, size_t k = 0) { T v; memcpy(&v, b + k * sizeof v, sizeof v); return double(v); };
    switch (i->second.type) {
        case 1: return uint8_t(*b); case 3: return at(uint16_t()); case 4: return at(uint32_t()); case 8: return at(int16_t()); case 9: return at(int32_t());
        case 5: return at(uint32_t(), 1) ? at(uint32_t()) / at(uint32_t(), 1) : 0;
        case 10: return at(int32_t(), 1) ? at(int32_t()) / at(int32_t(), 1) : 0;
        case 11: return at(float()); case 12: return at(double());
    }
    return 0;
}
std::string Exif::captured() const {
    for (auto s : {text(true, 0x9003), text(true, 0x9004), text(false, 0x132)}) if (!s.empty()) return s;
    return {};
}

static Exif read_exif(const uint8_t* p, size_t size, const std::string& path);
Exif read_exif(const std::string& path) { Mapped f(path); return read_exif(f.p, f.n, path); }
static Exif read_exif(const uint8_t* p, size_t size, const std::string& path) {
    Exif e; const struct { const uint8_t* p; size_t n; } f{p, size};
    if (!f.p || f.n < 128) return e;
    if (p[0] == 0xff && p[1] == 0xd8) parse_jpeg(p, f.n, 0, e);
    else if (!memcmp(p, "\x89PNG", 4)) {
        e.width = int(be(p + 16, 4)); e.height = int(be(p + 20, 4));
        for (size_t at = 8; at + 12 < f.n;) { const size_t n = be(p + at, 4); if (at + 12 + n > f.n) break; if (!memcmp(p + at + 4, "eXIf", 4)) { int w = e.width, h = e.height; parse_tiff(p + at + 8, n, at + 8, e); e.width = w; e.height = h; } at += 12 + n; }
    } else if (!memcmp(p, "FUJIFILMCCD-RAW", 15)) {
        const size_t at = be(p + 84, 4), n = be(p + 88, 4);
        if (at + n <= f.n && n > 100) { parse_jpeg(p + at, n, at, e); e.jpegs.push_back({at, n}); }
    } else if (!memcmp(p + 4, "ftyp", 4) || !memcmp(p, "RIFF", 4)) {
        const size_t n = std::min<size_t>(f.n, 8 << 20);
        for (const char* key : {"CMT1", "CMT2", "CMT4"}) if (auto q = find(p, n, key, 4)) {     // Canon CR3
            Exif part; parse_tiff(q + 4, n - size_t(q + 4 - p), size_t(q + 4 - p), part);
            if (key[3] == '1') { e = part; e.jpegs.clear(); } else (key[3] == '2' ? e.photo : e.gps) = part.image;
        }
        if (e.image.empty()) if (auto q = find(p, n, "Exif\0\0", 6)) { parse_tiff(q + 6, n - size_t(q + 6 - p), 0, e); e.jpegs.clear(); }
        if (e.image.empty() && !memcmp(p, "RIFF", 4)) if (auto q = find(p, f.n, "EXIF", 4)) { parse_tiff(q + 8, f.n - size_t(q + 8 - p), 0, e); e.jpegs.clear(); }
        if (memcmp(p + 8, "crx", 3)) e.width = e.height = 0;
    } else parse_tiff(p, f.n, 0, e);
    if (!path.empty() && (!e.width || !e.height)) {
        auto w = wic(); ComPtr<IWICBitmapDecoder> d; ComPtr<IWICBitmapFrameDecode> r; UINT a = 0, b = 0;
        if (w && SUCCEEDED(w->CreateDecoderFromFilename(wide(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d)) && SUCCEEDED(d->GetFrame(0, &r)) && SUCCEEDED(r->GetSize(&a, &b))) {
            e.width = int(a); e.height = int(b);
            if (!memcmp(p + 4, "ftyp", 4)) e.image.erase(0x112);    // already upright
        }
    }
    return e;
}

int cf_load_image_linear(const char* path, uint32_t edge, float** rgba, uint32_t* w, uint32_t* h, int* isRaw) {
    if (!path || !rgba || !w || !h) return -1;
    const bool raw = raw_extension(extension(path));
    if (isRaw) *isRaw = raw;
    if (raw) return -2;                         // the caller continues with koma-raw
    try {
        Frame f;
        if (!decode_file(path, edge, false, f)) return -4;
        const size_t n = f.px.size() * sizeof(float);
        *rgba = static_cast<float*>(malloc(n));
        if (!*rgba) return -5;
        memcpy(*rgba, f.px.data(), n); *w = uint32_t(f.w); *h = uint32_t(f.h);
        return 0;
    } catch (const std::bad_alloc&) { return -5; }
}
void cf_free_image(float* p) { free(p); }

static id frame_jpeg(const Frame& f) {
    std::vector<uint8_t> px(f.w * f.h * 4);
    for (size_t i = 0; i < px.size(); ++i) px[i] = uint8_t(std::lround(std::clamp(koma::oetf_channel(koma::ColorSpace::SRGB, std::clamp(f.px[i], 0.f, 1.f)), 0.f, 1.f) * 255));
    return encode_rgba8_jpeg(px.data(), uint32_t(f.w), uint32_t(f.h), .82f, kCGColorSpaceSRGB);
}
id thumbnail_jpeg(const std::string& path, int edge) {
    Frame f;
    if (!raw_extension(extension(path))) return decode_file(path, edge, true, f) ? frame_jpeg(f) : id();
    const Exif e = read_exif(path); Mapped m(path);
    std::pair<size_t, size_t> best{}; int bestLong = 0;
    for (auto& j : e.jpegs) {
        if (j.first + j.second > m.n) continue;
        Exif x; parse_jpeg(m.p + j.first, j.second, 0, x); const int l = std::max(x.width, x.height);
        if (l >= edge ? bestLong < edge || l < bestLong : l > bestLong) { best = j; bestLong = l; }
    }
    return bestLong >= edge / 2 && decode_memory(m.p + best.first, best.second, e.orientation(), edge, true, f) ? frame_jpeg(f) : id();
}
id shrink_jpeg(const id& jpeg, int edge) { Frame f; return jpeg && decode_memory(reinterpret_cast<const uint8_t*>(jpeg->str.data()), jpeg->str.size(), 1, edge, true, f) ? frame_jpeg(f) : id(); }

static CGImageRef frame_image(const Frame& f) {
    auto* out = static_cast<uint16_t*>(malloc(f.w * f.h * 8)); if (!out) return nullptr;
    const koma::Mat3 m = koma::rgb_to_rgb_matrix(koma::ColorSpace::SRGB, koma::ColorSpace::DisplayP3);
    parallel_rows(f.h, [&](size_t y) { for (size_t i = y * f.w; i < (y + 1) * f.w; ++i) {
        const koma::Vec3 c = koma::oetf(koma::ColorSpace::DisplayP3, koma::clamp_vec3(m.mul(koma::Vec3{f.px[4 * i], f.px[4 * i + 1], f.px[4 * i + 2]}), 0, 1));
        out[4 * i] = uint16_t(c.x * 65535 + .5f); out[4 * i + 1] = uint16_t(c.y * 65535 + .5f); out[4 * i + 2] = uint16_t(c.z * 65535 + .5f); out[4 * i + 3] = 65535;
    } });
    return new CGImage{f.w, f.h, 16, kCGColorSpaceDisplayP3, std::shared_ptr<void>(out, free)};
}
CGImageRef image_from_data(const id& d, uint32_t edge) {
    Frame f; const auto* p = reinterpret_cast<const uint8_t*>(d->str.data()); const size_t n = d->str.size();
    const bool heif = n > 12 && !memcmp(p + 4, "ftyp", 4);
    return n && decode_memory(p, n, heif ? 1 : read_exif(p, n, "").orientation(), edge, edge != 0, f) ? frame_image(f) : nullptr;
}
CGImageRef image_from_file(const std::string& path, uint32_t edge) {
    if (raw_extension(extension(path))) { id j = thumbnail_jpeg(path, edge ? int(edge) : 1600); return j ? image_from_data(j, 0) : nullptr; }
    Frame f; return decode_file(path, edge, edge != 0, f) ? frame_image(f) : nullptr;
}
std::string image_profile_name(const std::string& path) {
    auto f = wic(); ComPtr<IWICBitmapDecoder> d; ComPtr<IWICBitmapFrameDecode> r; UINT n = 0; std::string icc;
    if (!f || FAILED(f->CreateDecoderFromFilename(wide(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d)) || FAILED(d->GetFrame(0, &r)) || FAILED(r->GetColorContexts(0, nullptr, &n)) || !n) return {};
    std::vector<ComPtr<IWICColorContext>> c(n); std::vector<IWICColorContext*> raw; for (auto& x : c) { f->CreateColorContext(&x); raw.push_back(x.Get()); }
    if (FAILED(r->GetColorContexts(n, raw.data(), &n))) return {};
    for (auto& x : c) { WICColorContextType t{}; UINT k = 0; if (SUCCEEDED(x->GetType(&t)) && t == WICColorContextProfile && SUCCEEDED(x->GetProfileBytes(0, nullptr, &k)) && k) { icc.resize(k); x->GetProfileBytes(k, reinterpret_cast<BYTE*>(icc.data()), &k); break; } }
    const auto* p = reinterpret_cast<const uint8_t*>(icc.data()); if (icc.size() < 132) return {};
    for (uint32_t i = 0, tags = std::min(be(p + 128, 4), 100u); i < tags && 144 + i * 12 <= icc.size(); ++i) {
        const uint8_t* t = p + 132 + i * 12; const size_t at = be(t + 4, 4), size = be(t + 8, 4); if (memcmp(t, "desc", 4) || at + size > icc.size() || size < 28) continue;
        if (!memcmp(p + at, "desc", 4)) { const size_t k = std::min<size_t>(be(p + at + 8, 4), size - 12); return std::string(reinterpret_cast<const char*>(p + at + 12), strnlen(reinterpret_cast<const char*>(p + at + 12), k)); }
        if (!memcmp(p + at, "mluc", 4)) { const size_t k = be(p + at + 20, 4), o = be(p + at + 24, 4); if (o + k > size) return {}; std::wstring w; for (size_t j = 0; j + 1 < k; j += 2) w += wchar_t(be(p + at + o + j, 2)); return utf8(w); }
    }
    return {};
}

id encode_rgba8_jpeg(const uint8_t* px, uint32_t w, uint32_t h, float quality, ColorName space) {
    std::vector<uint8_t> bgr(size_t(w) * h * 3);
    for (size_t i = 0; i < size_t(w) * h; ++i) { bgr[3 * i] = px[4 * i + 2]; bgr[3 * i + 1] = px[4 * i + 1]; bgr[3 * i + 2] = px[4 * i]; }
    return wic_encode(bgr.data(), w, h, GUID_ContainerFormatJpeg, quality, space);
}

static void export_tags(const Exif& e, size_t w, size_t h, bool stripGPS, Tags& image, Tags& photo, Tags& gps) {
    for (uint16_t t : {0x10e, 0x10f, 0x110, 0x132, 0x13b, 0x8298}) if (auto i = e.image.find(t); i != e.image.end()) image[t] = i->second;
    image[0x112] = tag<uint16_t>(3, {1});
    image[0x131] = ascii(std::string("Koma ") + kKomaVersion);
    if (!e.photo.empty()) {
        photo = e.photo;
        for (uint16_t t : {0x927c, 0xa005, 0xa001}) photo.erase(t);    // maker notes point into the source file
        photo[0xa002] = tag<uint32_t>(4, {uint32_t(w)}); photo[0xa003] = tag<uint32_t>(4, {uint32_t(h)});
    }
    if (!stripGPS) gps = e.gps;
}
static uint32_t attach(std::string& s, Tags image, const Tags& photo, const Tags& gps) {
    if (!photo.empty()) image[0x8769] = tag<uint32_t>(4, {write_directory(s, photo)});
    if (!gps.empty()) image[0x8825] = tag<uint32_t>(4, {write_directory(s, gps)});
    return write_directory(s, image);
}
std::string export_exif(const std::string& source, size_t w, size_t h, bool stripGPS) {
    const Exif e = read_exif(source);
    Tags image, photo, gps; export_tags(e, w, h, stripGPS, image, photo, gps);
    std::string s("II*\0\0\0\0\0", 8);
    const uint32_t at = attach(s, image, photo, gps); memcpy(&s[4], &at, 4);
    return s;
}

static CGImageRef to_8_bits(CGImageRef m) {
    const size_t n = m->w * m->h * 4; auto* out = static_cast<uint8_t*>(malloc(n)); if (!out) return nullptr; auto* p = static_cast<const uint16_t*>(m->pixels.get());
    for (size_t i = 0; i < n; ++i) out[i] = uint8_t((p[i] + 128) / 257);
    return new CGImage{m->w, m->h, 8, m->space, std::shared_ptr<void>(out, free)};
}
static id encode_tiff(CGImageRef m, const std::string& exif) {
    const size_t w = m->w, h = m->h, row = w * 6;
    if (row * h > 0xf0000000) return nullptr;
    std::string s("II*\0\0\0\0\0", 8); s.reserve(row * h + 100000);
    const size_t base = s.size(); s.resize(base + row * h);
    parallel_rows(h, [&](size_t y) {
        auto* d = reinterpret_cast<uint16_t*>(&s[base + y * row]);
        auto* p = static_cast<const uint16_t*>(m->pixels.get()) + y * w * 4;
        for (size_t x = 0; x < w; ++x) for (int c = 0; c < 3; ++c) d[3 * x + c] = p[4 * x + c];
    });
    Tags image, photo, gps; Exif e; parse_tiff(reinterpret_cast<const uint8_t*>(exif.data()), exif.size(), 0, e);
    image = e.image; photo = e.photo; gps = e.gps; image.erase(0x8769); image.erase(0x8825);
    const std::string& icc = icc_profile(m->space); const uint32_t strip = 64;
    ExifTag offsets{4, 0, {}}, sizes{4, 0, {}};
    for (size_t y = 0; y < h; y += strip) { put(offsets.data, uint32_t(base + y * row)); put(sizes.data, uint32_t(std::min<size_t>(strip, h - y) * row)); ++offsets.count; ++sizes.count; }
    image[0x100] = tag<uint32_t>(4, {uint32_t(w)}); image[0x101] = tag<uint32_t>(4, {uint32_t(h)}); image[0x102] = tag<uint16_t>(3, {16, 16, 16}); image[0x103] = tag<uint16_t>(3, {1});
    image[0x106] = tag<uint16_t>(3, {2}); image[0x111] = offsets; image[0x112] = tag<uint16_t>(3, {1}); image[0x115] = tag<uint16_t>(3, {3}); image[0x116] = tag<uint32_t>(4, {strip}); image[0x117] = sizes;
    image[0x11a] = image[0x11b] = tag<uint32_t>(5, {72, 1}); image[0x11a].count = image[0x11b].count = 1; image[0x11c] = tag<uint16_t>(3, {1}); image[0x128] = tag<uint16_t>(3, {2});
    image[0x8773] = ExifTag{7, uint32_t(icc.size()), icc};
    const uint32_t at = attach(s, image, photo, gps); memcpy(&s[4], &at, 4);
    return make_data(std::move(s));
}
static id encode_gray_jpeg(const GainMap& g, float quality) {
    std::vector<uint8_t> bgr(g.px.size() * 3); for (size_t i = 0; i < g.px.size(); ++i) bgr[3 * i] = bgr[3 * i + 1] = bgr[3 * i + 2] = g.px[i];
    return wic_encode(bgr.data(), uint32_t(g.w), uint32_t(g.h), GUID_ContainerFormatJpeg, quality, kCGColorSpaceSRGB);
}
id encode_image(CGImageRef m, const std::string& format, double quality, const std::string& exif, bool gainMap, int* bits) {
    if (bits) *bits = m->bits;
    if (format == "heic") {
        if (!gainMap) return encode_heic(m, quality, exif, nullptr, icc_profile(m->space), bits);
        CGImageRef base = m->bits == 16 ? to_8_bits(m) : CGImageRetain(m); if (!base) return nullptr;       // 8 bits beside a gain map, as in the original
        const GainMap g = highlight_gain_map(m); id out = encode_heic(base, quality, exif, &g, icc_profile(m->space), bits); CGImageRelease(base); return out;
    }
    if (gainMap && format == "jpg") {
        id base = encode_image(m, format, quality, exif), map = encode_gray_jpeg(highlight_gain_map(m), .9f); if (!base || !map) return nullptr;
        return make_data(join_gain_map_jpeg(base->str, map->str));
    }
    if (format == "tiff16") return m->bits == 16 ? encode_tiff(m, exif) : id();
    if (m->bits != 8 || (format != "jpg" && format != "png")) return nullptr;
    const bool jpg = format == "jpg"; const auto* px = static_cast<const uint8_t*>(m->pixels.get());
    std::vector<uint8_t> bgr(m->w * m->h * 3);
    for (size_t i = 0; i < m->w * m->h; ++i) { bgr[3 * i] = px[4 * i + 2]; bgr[3 * i + 1] = px[4 * i + 1]; bgr[3 * i + 2] = px[4 * i]; }
    id out = wic_encode(bgr.data(), uint32_t(m->w), uint32_t(m->h), jpg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng, float(quality), m->space);
    if (!out || exif.empty()) return out;
    std::string& s = out->str;
    if (jpg) {
        if (exif.size() > 65000) return out;
        const size_t at = uint8_t(s[3]) == 0xe0 ? 4 + size_t(uint8_t(s[4])) * 256 + uint8_t(s[5]) : 2, n = exif.size() + 8;
        s.insert(at, std::string{char(0xff), char(0xe1), char(n >> 8), char(n)} + std::string("Exif\0\0", 6) + exif);
    } else {
        auto u32 = [](uint32_t v) { return std::string{char(v >> 24), char(v >> 16), char(v >> 8), char(v)}; };
        const std::string body = "eXIf" + exif;
        s.insert(33, u32(uint32_t(exif.size())) + body + u32(crc32(body)));
    }
    return out;
}

CGImageRef convert_image(CGImageRef m, size_t nw, size_t nh, ColorName space) {
    const float top = m->bits == 16 ? 65535.f : 255.f; const size_t count = m->w * m->h * 4;
    std::vector<float> px(count);
    if (m->bits == 16) { auto p = static_cast<const uint16_t*>(m->pixels.get()); for (size_t i = 0; i < count; ++i) px[i] = p[i]; }
    else { auto p = static_cast<const uint8_t*>(m->pixels.get()); for (size_t i = 0; i < count; ++i) px[i] = p[i]; }
    if (space != m->space) {
        static const koma::ColorSpace all[] = {koma::ColorSpace::SRGB, koma::ColorSpace::DisplayP3, koma::ColorSpace::AdobeRGB, koma::ColorSpace::ProPhotoRGB};
        const auto from = all[m->space], to = all[space]; const auto mat = koma::rgb_to_rgb_matrix(from, to);
        parallel_rows(m->h, [&](size_t y) {
            for (float* p = &px[y * m->w * 4], *e = p + m->w * 4; p < e; p += 4) {
                auto c = mat.mul(koma::eotf(from, {p[0] / top, p[1] / top, p[2] / top}));
                c = koma::oetf(to, koma::clamp_vec3(c, 0, 1)); p[0] = c.x * top; p[1] = c.y * top; p[2] = c.z * top;
            }
        });
    }
    if (nw != m->w || nh != m->h) px = lanczos(px.data(), m->w, m->h, nw, nh, double(nw) / m->w, double(nh) / m->h);
    void* out = malloc(nw * nh * 4 * (m->bits / 8));
    if (!out) return nullptr;
    for (size_t i = 0; i < px.size(); ++i) { const float v = std::clamp(px[i], 0.f, top) + .5f; if (m->bits == 16) static_cast<uint16_t*>(out)[i] = uint16_t(v); else static_cast<uint8_t*>(out)[i] = uint8_t(v); }
    return new CGImage{nw, nh, m->bits, space, std::shared_ptr<void>(out, free)};
}
