#include "heif.hpp"
#undef self
#undef __attribute__
#undef small
#include "../../platform/common/koma_color_space.hpp"
#include "resample.hpp"
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <codecapi.h>
#include <strmif.h>
#include <wrl/client.h>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfuuid.lib")
using Microsoft::WRL::ComPtr;

namespace {
constexpr size_t kTile = 512;                 // the tile size phones and cameras use
struct Coded { std::string config; std::vector<std::string> tiles; int bits = 8; };
using Fill = std::function<void(size_t tile, uint8_t* nv12, size_t stride)>;      // NV12 or P010

void u8(std::string& s, uint32_t v) { s += char(v); }
void u16(std::string& s, uint32_t v) { u8(s, v >> 8); u8(s, v); }
void u32(std::string& s, uint32_t v) { u16(s, v >> 16); u16(s, v); }
std::string box(const char* type, const std::string& body) { std::string s; u32(s, uint32_t(body.size() + 8)); return s + std::string(type, 4) + body; }
std::string full(const char* type, uint32_t version, uint32_t flags, const std::string& body) { std::string s; u32(s, version << 24 | flags); return box(type, s + body); }

// Splits an Annex B stream into its units, without start codes.
std::vector<std::string> units(const uint8_t* p, size_t n) {
    std::vector<std::string> out; size_t from = 0; bool open = false;
    for (size_t i = 0; i + 3 <= n; ++i) if (!p[i] && !p[i + 1] && p[i + 2] == 1) { if (open) { size_t e = i; while (e > from && !p[e - 1]) --e; out.emplace_back(reinterpret_cast<const char*>(p + from), e - from); } from = i + 3; open = true; i += 2; }
    if (open) out.emplace_back(reinterpret_cast<const char*>(p + from), n - from);
    return out;
}
std::string decoder_config(const std::string& vps, const std::string& sps, const std::string& pps, int bits, bool gray) {
    std::string r; for (size_t i = 0; i < sps.size() && r.size() < 24; ++i) if (!(i >= 2 && sps[i] == 3 && !sps[i - 1] && !sps[i - 2])) r += sps[i];
    std::string c; u8(c, 1); c += r.substr(3, 12); u16(c, 0xf000); u8(c, 0xfc); u8(c, 0xfc | 1); u8(c, 0xf8 | uint32_t(bits - 8)); u8(c, 0xf8 | uint32_t(bits - 8)); u16(c, 0); u8(c, 1 << 3 | 1 << 2 | 3); u8(c, 3); (void)gray;
    int type = 32; for (auto* s : {&vps, &sps, &pps}) { u8(c, 0x80 | uint32_t(type++)); u16(c, 1); u16(c, uint32_t(s->size())); c += *s; }
    return c;
}

bool encode_with(IMFActivate* activate, bool hardware, size_t count, int bits, int qp, const Fill& fill, Coded& out) {
    ComPtr<IMFTransform> t; if (FAILED(activate->ActivateObject(IID_PPV_ARGS(&t)))) return false;
    struct Off { IMFActivate* a; ~Off() { a->ShutdownObject(); } } off{activate};
    ComPtr<IMFMediaEventGenerator> events; ComPtr<IMFAttributes> a; UINT32 async = 0;
    if (SUCCEEDED(t->GetAttributes(&a)) && SUCCEEDED(a->GetUINT32(MF_TRANSFORM_ASYNC, &async)) && async) { a->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE); if (FAILED(t.As(&events))) return false; }
    ComPtr<ICodecAPI> codec; t.As(&codec); auto set = [&](const GUID& key, UINT32 v) { VARIANT x{}; x.vt = VT_UI4; x.ulVal = v; return codec ? codec->SetValue(&key, &x) : E_FAIL; };
    set(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality); set(CODECAPI_AVEncMPVGOPSize, 1); set(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
    const GUID format = bits == 10 ? MFVideoFormat_P010 : MFVideoFormat_NV12;
    auto type = [&](const GUID& sub) { ComPtr<IMFMediaType> m; MFCreateMediaType(&m); m->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); m->SetGUID(MF_MT_SUBTYPE, sub); MFSetAttributeSize(m.Get(), MF_MT_FRAME_SIZE, UINT32(kTile), UINT32(kTile)); MFSetAttributeRatio(m.Get(), MF_MT_FRAME_RATE, 30, 1); MFSetAttributeRatio(m.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        m->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive); m->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255); m->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601); return m; };
    ComPtr<IMFMediaType> to = type(MFVideoFormat_HEVC), from = type(format); to->SetUINT32(MF_MT_AVG_BITRATE, 200000000); to->SetUINT32(MF_MT_MPEG2_PROFILE, bits == 10 ? eAVEncH265VProfile_Main_420_10 : eAVEncH265VProfile_Main_420_8);
    if (FAILED(t->SetOutputType(0, to.Get(), 0)) || FAILED(t->SetInputType(0, from.Get(), 0))) return false;
    set(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality);
    { VARIANT x{}; x.vt = VT_UI8; x.ullVal = uint64_t(qp) | uint64_t(qp) << 16 | uint64_t(qp) << 32; if (codec && FAILED(codec->SetValue(&CODECAPI_AVEncVideoEncodeQP, &x))) set(CODECAPI_AVEncVideoEncodeQP, UINT32(qp)); }
    set(CODECAPI_AVEncCommonQuality, UINT32(std::clamp(100 - (qp - 8) * 2, 1, 100))); (void)hardware;
    std::string vps, sps, pps; out.tiles.clear(); bool bad = false;
    ComPtr<IMFMediaType> now; if (SUCCEEDED(t->GetOutputCurrentType(0, &now))) { UINT32 n = 0; if (SUCCEEDED(now->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &n)) && n) { std::vector<uint8_t> b(n); now->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, b.data(), n, nullptr); for (auto& u : units(b.data(), n)) { const int k = u[0] >> 1 & 63; if (k == 32) vps = u; if (k == 33) sps = u; if (k == 34) pps = u; } } }
    size_t sent = 0;
    auto feed = [&] {
        ComPtr<IMFMediaBuffer> b; ComPtr<IMFSample> s; const size_t stride = kTile * size_t(bits == 10 ? 2 : 1), bytes = stride * kTile * 3 / 2; BYTE* p = nullptr;
        if (FAILED(MFCreateMemoryBuffer(DWORD(bytes), &b)) || FAILED(MFCreateSample(&s)) || FAILED(b->Lock(&p, nullptr, nullptr))) return false;
        fill(sent, p, stride); b->Unlock(); b->SetCurrentLength(DWORD(bytes)); s->AddBuffer(b.Get()); s->SetSampleTime(LONGLONG(sent) * 333333); s->SetSampleDuration(333333);
        set(CODECAPI_AVEncVideoForceKeyFrame, 1); const HRESULT h = t->ProcessInput(0, s.Get(), 0); if (h == MF_E_NOTACCEPTING) return true; if (FAILED(h)) return false; ++sent; return true;
    };
    auto drain = [&]() -> HRESULT {
        MFT_OUTPUT_STREAM_INFO info{}; t->GetOutputStreamInfo(0, &info); MFT_OUTPUT_DATA_BUFFER o{}; ComPtr<IMFSample> mine; ComPtr<IMFMediaBuffer> room; DWORD status = 0;
        if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) { MFCreateSample(&mine); MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize, 1 << 21), &room); mine->AddBuffer(room.Get()); o.pSample = mine.Get(); }
        const HRESULT h = t->ProcessOutput(0, 1, &o, &status); if (o.pEvents) o.pEvents->Release();
        if (h == MF_E_TRANSFORM_STREAM_CHANGE) { ComPtr<IMFMediaType> m; if (SUCCEEDED(t->GetOutputAvailableType(0, 0, &m))) t->SetOutputType(0, m.Get(), 0); return S_OK; }
        if (FAILED(h)) return h;
        ComPtr<IMFSample> s = o.pSample; if (!mine && o.pSample) o.pSample->Release();
        ComPtr<IMFMediaBuffer> b; BYTE* p = nullptr; DWORD n = 0; if (!s || FAILED(s->ConvertToContiguousBuffer(&b)) || FAILED(b->Lock(&p, nullptr, &n))) return E_FAIL;
        std::string tile; for (auto& u : units(p, n)) { const int k = u.empty() ? -1 : u[0] >> 1 & 63; if (k == 32) vps = u; else if (k == 33) { if (!sps.empty() && sps != u) bad = true; sps = u; } else if (k == 34) pps = u; else if (k >= 0 && k < 32) { if (k < 16 || k > 21) bad = true; u32(tile, uint32_t(u.size())); tile += u; } }
        b->Unlock(); if (!tile.empty()) out.tiles.push_back(std::move(tile)); return S_OK;
    };
    t->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0); t->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    if (events) {
        bool ended = false; const ULONGLONG stop = GetTickCount64() + 60000;
        while (!ended && !bad && GetTickCount64() < stop) {
            ComPtr<IMFMediaEvent> e; const HRESULT h = events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &e); if (h == MF_E_NO_EVENTS_AVAILABLE) { Sleep(1); continue; } if (FAILED(h)) return false;
            MediaEventType k = MEUnknown; e->GetType(&k);
            if (k == METransformNeedInput) { if (sent < count) { if (!feed()) return false; if (sent == count) { t->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0); t->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0); } } }
            else if (k == METransformHaveOutput) { if (FAILED(drain())) return false; }
            else if (k == METransformDrainComplete) ended = true; else if (k == MEError) return false;
        }
    } else {
        while (sent < count && !bad) { const size_t before = sent; if (!feed()) return false; HRESULT h; while (SUCCEEDED(h = drain())) {} if (h != MF_E_TRANSFORM_NEED_MORE_INPUT) return false; (void)before; }
        t->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0); t->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0); while (SUCCEEDED(drain())) {}
    }
    if (bad || out.tiles.size() != count || vps.empty() || sps.size() < 16 || pps.empty()) return false;
    out.bits = bits; out.config = decoder_config(vps, sps, pps, bits, false); return true;
}
bool encode_tiles(size_t count, bool deep, int qp, const std::function<Fill(int bits)>& source, Coded& out) {
    static const HRESULT started = MFStartup(MF_VERSION); if (FAILED(started)) return false;
    if (const char* e = getenv("KOMA_HEVC"); e && !strcmp(e, "none")) return false;       // for tests: a PC without an encoder
    const MFT_REGISTER_TYPE_INFO want{MFMediaType_Video, MFVideoFormat_HEVC};
    // The software encoder of the HEVC extension has 8 bits only, so 10 bits come from the graphics driver.
    for (int bits : {10, 8}) { if (bits == 10 && !deep) continue;
        for (UINT32 flags : {UINT32(MFT_ENUM_FLAG_HARDWARE), UINT32(MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT)}) {
            if (getenv("KOMA_HEVC") && flags == UINT32(MFT_ENUM_FLAG_HARDWARE)) continue;
            IMFActivate** list = nullptr; UINT32 n = 0; if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &want, &list, &n))) continue;
            bool ok = false; for (UINT32 i = 0; i < n; ++i) { if (!ok) ok = encode_with(list[i], flags == MFT_ENUM_FLAG_HARDWARE, count, bits, qp, source(bits), out); list[i]->Release(); }
            CoTaskMemFree(list); if (ok) return true;
        } }
    return false;
}

// Full range BT.601, chroma centred between the pixels of each 2 x 2 block. Edges are repeated to fill the last tiles.
Fill photo_tiles(CGImageRef m, size_t columns, int bits) {
    return [=](size_t tile, uint8_t* out, size_t stride) {
        const size_t x0 = tile % columns * kTile, y0 = tile / columns * kTile; const float in = m->bits == 16 ? 65535.f : 255.f, top = float((1 << bits) - 1), half = float(1 << (bits - 1)); const int shift = bits == 10 ? 6 : 0;
        auto put = [&](uint8_t* row, size_t i, float v) { const int q = int(std::clamp(v, 0.f, top) + .5f); if (bits == 10) reinterpret_cast<uint16_t*>(row)[i] = uint16_t(q << shift); else row[i] = uint8_t(q); };
        auto rgb = [&](size_t x, size_t y, float* c) { const size_t i = (std::min(y, m->h - 1) * m->w + std::min(x, m->w - 1)) * 4; for (int k = 0; k < 3; ++k) c[k] = (m->bits == 16 ? static_cast<const uint16_t*>(m->pixels.get())[i + size_t(k)] : static_cast<const uint8_t*>(m->pixels.get())[i + size_t(k)]) / in; };
        std::vector<std::array<float, 2>> sums(kTile / 2);
        for (size_t y = 0; y < kTile; ++y) {
            if (!(y & 1)) std::fill(sums.begin(), sums.end(), std::array<float, 2>{});
            for (size_t x = 0; x < kTile; ++x) { float c[3]; rgb(x0 + x, y0 + y, c); const float l = .299f * c[0] + .587f * c[1] + .114f * c[2]; put(out + y * stride, x, l * top); sums[x / 2][0] += (c[2] - l) / 1.772f; sums[x / 2][1] += (c[0] - l) / 1.402f; }
            if (y & 1) for (size_t x = 0; x < kTile / 2; ++x) for (size_t k = 0; k < 2; ++k) put(out + (kTile + y / 2) * stride, x * 2 + k, sums[x][k] / 4 * top + half);
        }
    };
}
Fill gain_tiles(const GainMap& g, size_t columns) {
    return [&g, columns](size_t tile, uint8_t* out, size_t stride) {
        const size_t x0 = tile % columns * kTile, y0 = tile / columns * kTile;
        for (size_t y = 0; y < kTile; ++y) for (size_t x = 0; x < kTile; ++x) out[y * stride + x] = g.px[std::min(y0 + y, g.h - 1) * g.w + std::min(x0 + x, g.w - 1)];
        memset(out + kTile * stride, 128, kTile / 2 * stride);
    };
}
// ISO 21496-1: one channel, applied in the colour space of the base picture, offsets 0, gamma 1.
std::string gain_metadata() {
    const uint32_t d = 1000000, top = uint32_t(std::lround(std::log2(double(kGainHeadroom)) * d)); std::string s; u16(s, 0); u16(s, 0); u8(s, 0x40);
    for (uint32_t v : {0u, d, top, d, 0u, d, top, d, d, d, 0u, d, 0u, d}) u32(s, v);
    return s;
}
}

GainMap highlight_gain_map(CGImageRef m) {
    static const koma::ColorSpace all[] = {koma::ColorSpace::SRGB, koma::ColorSpace::DisplayP3, koma::ColorSpace::AdobeRGB, koma::ColorSpace::ProPhotoRGB}; const auto space = all[m->space];
    const float in = m->bits == 16 ? 65535.f : 255.f; std::vector<float> light(size_t(in) + 1); for (size_t i = 0; i < light.size(); ++i) { const float v = float(i) / in; light[i] = koma::eotf(space, {v, v, v}).x; }
    const auto mat = koma::rgb_to_rgb_matrix(space, koma::ColorSpace::DisplayP3); const float scale = 255 / std::log2(kGainHeadroom);
    GainMap g{(m->w + 1) / 2, (m->h + 1) / 2, {}}; g.px.resize(g.w * g.h);
    parallel_rows(g.h, [&](size_t y) { for (size_t x = 0; x < g.w; ++x) {
        float sum = 0;
        for (size_t j = 0; j < 2; ++j) for (size_t i = 0; i < 2; ++i) {
            const size_t at = (std::min(y * 2 + j, m->h - 1) * m->w + std::min(x * 2 + i, m->w - 1)) * 4; auto v = [&](size_t k) { return light[m->bits == 16 ? static_cast<const uint16_t*>(m->pixels.get())[at + k] : static_cast<const uint8_t*>(m->pixels.get())[at + k]]; };
            const auto c = mat.mul(koma::Vec3{v(0), v(1), v(2)});
            const float lum = 0.2289745641f * std::max(0.f, c.x) + 0.6917385218f * std::max(0.f, c.y) + 0.0792869141f * std::max(0.f, c.z), t = std::clamp((lum - 0.70f) / 0.30f, 0.0f, 1.0f), knee = t * t * (3.0f - 2.0f * t);
            if (lum > 0.70f) sum += std::log2(1.0f + (kGainHeadroom - 1.0f) * std::pow(knee, 1.35f));
        }
        g.px[y * g.w + x] = uint8_t(std::clamp(sum / 4 * scale, 0.f, 255.f) + .5f);
    } });
    return g;
}

id encode_heic(CGImageRef m, double quality, const std::string& exif, const GainMap* gain, const std::string& icc, int* bits) {
    const int qp = std::clamp(int(std::lround(10 + (1 - quality) * 45)), 8, 48); const size_t cols = (m->w + kTile - 1) / kTile, rows = (m->h + kTile - 1) / kTile;
    if (cols > 256 || rows > 256) return nullptr;
    Coded main, extra; if (!encode_tiles(cols * rows, m->bits == 16, qp, [&](int b) { return photo_tiles(m, cols, b); }, main)) return nullptr;
    size_t gc = 0, gr = 0; if (gain) { gc = (gain->w + kTile - 1) / kTile; gr = (gain->h + kTile - 1) / kTile; if (!encode_tiles(gc * gr, false, std::min(qp + 6, 30), [&](int) { return gain_tiles(*gain, gc); }, extra)) return nullptr; }

    struct Item { uint32_t id; const char* type; std::string data; bool hidden; std::vector<uint32_t> properties; }; std::vector<Item> items; std::vector<std::string> properties; std::string references;
    auto property = [&](const std::string& b) { for (size_t i = 0; i < properties.size(); ++i) if (properties[i] == b) return uint32_t(i + 1); properties.push_back(b); return uint32_t(properties.size()); };
    auto size_of = [&](size_t w, size_t h) { std::string s; u32(s, uint32_t(w)); u32(s, uint32_t(h)); return property(full("ispe", 0, 0, s)); };
    auto depth = [&](int n, int b) { std::string s; u8(s, uint32_t(n)); for (int i = 0; i < n; ++i) u8(s, uint32_t(b)); return property(full("pixi", 0, 0, s)); };
    auto nclx = [&](int primaries, int transfer, int matrix) { std::string s = "nclx"; u16(s, uint32_t(primaries)); u16(s, uint32_t(transfer)); u16(s, uint32_t(matrix)); u8(s, 0x80); return property(box("colr", s)); };
    auto refer = [&](const char* type, uint32_t from, const std::vector<uint32_t>& to) { std::string s; u16(s, from); u16(s, uint32_t(to.size())); for (uint32_t v : to) u16(s, v); references += box(type, s); };
    const bool p3 = m->space == kCGColorSpaceDisplayP3; const int primaries = p3 ? 12 : m->space == kCGColorSpaceSRGB ? 1 : 2, transfer = primaries == 2 ? 2 : 13;
    const uint32_t color = nclx(primaries, transfer, 6), profile = icc.empty() ? 0 : property(box("colr", "prof" + icc));
    auto picture = [&](Coded& c, size_t w, size_t h, size_t columns, size_t lines, bool gray) {      // returns the id of the grid
        const uint32_t config = 0x8000 | property(box("hvcC", c.config)), tile = size_of(kTile, kTile), deep = depth(3, c.bits); std::vector<uint32_t> ids; const uint32_t grid = uint32_t(items.size() + c.tiles.size() + 1);
        for (auto& t : c.tiles) { ids.push_back(uint32_t(items.size() + 1)); std::vector<uint32_t> p{config, tile, deep, gray ? nclx(2, 2, 6) : color}; if (!gray && profile) p.push_back(profile); items.push_back({ids.back(), "hvc1", std::move(t), true, p}); }
        std::string s; const bool wide = w > 65535 || h > 65535; u8(s, 0); u8(s, wide); u8(s, uint32_t(lines - 1)); u8(s, uint32_t(columns - 1)); if (wide) { u32(s, uint32_t(w)); u32(s, uint32_t(h)); } else { u16(s, uint32_t(w)); u16(s, uint32_t(h)); }
        std::vector<uint32_t> p{size_of(w, h), deep, gray ? nclx(2, 2, 6) : color}; if (!gray && profile) p.push_back(profile);
        items.push_back({grid, "grid", s, gray, p}); refer("dimg", grid, ids); return grid;
    };
    const uint32_t primary = picture(main, m->w, m->h, cols, rows, false); uint32_t tone = 0;
    if (gain) {
        const uint32_t map = picture(extra, gain->w, gain->h, gc, gr, true); tone = uint32_t(items.size() + 1);
        std::vector<uint32_t> p{size_of(m->w, m->h), depth(3, 10), nclx(primaries, 16, 6)}; if (profile) p.push_back(profile);
        items.push_back({tone, "tmap", std::string(1, '\0') + gain_metadata(), false, p}); refer("dimg", tone, {primary, map});
    }
    if (!exif.empty()) { std::string s; u32(s, 0); const uint32_t at = uint32_t(items.size() + 1); items.push_back({at, "Exif", s + exif, true, {}}); refer("cdsc", at, {primary}); }

    std::string handler; u32(handler, 0); handler += "pict"; handler += std::string(13, '\0'); std::string first; u16(first, primary);
    std::string info; u16(info, uint32_t(items.size())); std::string map; u32(map, 0); std::string maps;
    for (auto& i : items) { std::string s; u16(s, i.id); u16(s, 0); s += i.type; s += '\0'; info += full("infe", 2, i.hidden, s); }
    uint32_t mapped = 0; for (auto& i : items) if (!i.properties.empty()) { ++mapped; u16(maps, i.id); u8(maps, uint32_t(i.properties.size())); for (uint32_t p : i.properties) { const bool must = p & 0x8000; u8(maps, (must ? 0x80 : 0) | (p & 0x7f)); } }
    map.clear(); u32(map, mapped); std::string stored; for (auto& p : properties) stored += p;
    const std::string ftyp = box("ftyp", std::string("heic\0\0\0\0mif1heicheix", 20) + (gain ? "tmap" : "")); std::string groups; if (tone) { std::string s; u32(s, uint32_t(items.size() + 1)); u32(s, 2); u32(s, tone); u32(s, primary); groups = box("grpl", full("altr", 0, 0, s)); }
    std::string meta; size_t base = 0;
    for (int pass = 0; pass < 2; ++pass) {      // the second pass knows where the data starts
        std::string s; u16(s, 0x4400); u16(s, uint32_t(items.size())); size_t at = base; for (auto& i : items) { u16(s, i.id); u16(s, 0); u16(s, 1); u32(s, uint32_t(at)); u32(s, uint32_t(i.data.size())); at += i.data.size(); }
        meta = full("meta", 0, 0, full("hdlr", 0, 0, handler) + full("pitm", 0, 0, first) + full("iloc", 0, 0, s) + full("iinf", 0, 0, info) + full("iref", 0, 0, references) + box("iprp", box("ipco", stored) + full("ipma", 0, 0, map + maps)) + groups);
        base = ftyp.size() + meta.size() + 8;
    }
    std::string out = ftyp + meta; size_t bytes = 8; for (auto& i : items) bytes += i.data.size(); if (out.size() + bytes > 0xffffffffull) return nullptr;
    out.reserve(out.size() + bytes); u32(out, uint32_t(bytes)); out += "mdat"; for (auto& i : items) out += i.data;
    if (bits) *bits = main.bits;
    return make_data(std::move(out));
}

std::string join_gain_map_jpeg(const std::string& primary, const std::string& gain) {
    auto segment = [](int marker, const std::string& body) { std::string s{char(0xff), char(marker)}; u16(s, uint32_t(body.size() + 2)); return s + body; };
    const std::string iso("urn:iso:std:iso:ts:21496:-1\0", 28), xmp("http://ns.adobe.com/xap/1.0/\0", 29); char top[32]; snprintf(top, sizeof top, "%.6f", std::log2(double(kGainHeadroom)));
    auto packet = [&](const std::string& body) { return xmp + "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"><rdf:Description rdf:about=\"\" xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" hdrgm:Version=\"1.0\"" + body + "</rdf:RDF></x:xmpmeta>"; };
    const std::string second = gain.substr(0, 2) + segment(0xe1, packet(std::string(" hdrgm:GainMapMin=\"0\" hdrgm:GainMapMax=\"") + top + "\" hdrgm:Gamma=\"1\" hdrgm:OffsetSDR=\"0\" hdrgm:OffsetHDR=\"0\" hdrgm:HDRCapacityMin=\"0\" hdrgm:HDRCapacityMax=\"" + top + "\" hdrgm:BaseRenditionIsHDR=\"False\"/>")) + segment(0xe2, iso + gain_metadata()) + gain.substr(2);
    const std::string directory = segment(0xe1, packet(" xmlns:Container=\"http://ns.google.com/photos/1.0/container/\" xmlns:Item=\"http://ns.google.com/photos/1.0/container/item/\"><Container:Directory><rdf:Seq><rdf:li rdf:parseType=\"Resource\"><Container:Item Item:Semantic=\"Primary\" Item:Mime=\"image/jpeg\"/></rdf:li><rdf:li rdf:parseType=\"Resource\"><Container:Item Item:Semantic=\"GainMap\" Item:Mime=\"image/jpeg\" Item:Length=\"" + std::to_string(second.size()) + "\"/></rdf:li></rdf:Seq></Container:Directory></rdf:Description>")) + segment(0xe2, iso + std::string(4, '\0'));
    // The index of the pictures goes after JFIF and EXIF, before the rest.
    size_t at = 2; while (at + 4 < primary.size() && (uint8_t(primary[at + 1]) == 0xe0 || (uint8_t(primary[at + 1]) == 0xe1 && primary.compare(at + 4, 4, "Exif") == 0))) at += 2 + size_t(uint8_t(primary[at + 2])) * 256 + uint8_t(primary[at + 3]);
    const size_t index = 4 + 4 + 82, total = primary.size() + directory.size() + index, header = at + directory.size() + 8; std::string m("MPF\0MM\0*", 8); u32(m, 8); u16(m, 3);
    auto entry = [&](uint32_t tag, uint32_t type, uint32_t n, uint32_t v) { u16(m, tag); u16(m, type); u32(m, n); u32(m, v); };
    u16(m, 0xb000); u16(m, 7); u32(m, 4); m += "0100"; entry(0xb001, 4, 1, 2); entry(0xb002, 7, 32, 50); u32(m, 0);
    u32(m, 0x030000); u32(m, uint32_t(total)); u32(m, 0); u32(m, 0); u32(m, 0); u32(m, uint32_t(second.size())); u32(m, uint32_t(total - header)); u32(m, 0);
    const std::string mpf = segment(0xe2, m); if (mpf.size() != index) return {};
    return primary.substr(0, at) + directory + mpf + primary.substr(at) + second;
}
