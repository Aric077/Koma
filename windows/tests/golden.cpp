// Renders a fixed set of cases through the public C ABI and writes raw float32 RGB files.
// The same source runs on macOS against the original Metal engine and on Windows against
// the port. compare.py then compares the two folders.
//
// Usage: golden <shaders> <recipes_dir> <tests_dir> <out_dir> [filter]
#include "chromafilm_metal.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

struct Image { uint32_t w = 0, h = 0; std::vector<float> d; };

// Built from integers and powers of two, so every platform gets identical floats.
static Image pattern(uint32_t w, uint32_t h) {
    Image im{w, h, std::vector<float>(size_t(w) * h * 4)};
    static const uint16_t patch[12][3] = {
        {7000, 5200, 4300}, {38000, 23000, 17500}, {8000, 13000, 22500}, {7000, 11000, 4500},
        {60000, 2500, 2000}, {3000, 40000, 3500}, {2500, 5000, 62000}, {52000, 42000, 1500},
        {46000, 5000, 34000}, {1500, 32000, 42000}, {12000, 12000, 12000}, {59000, 59000, 59000}};
    auto put = [&](uint32_t x, uint32_t y, float r, float g, float b) {
        float* p = &im.d[(size_t(y) * w + x) * 4];
        p[0] = r; p[1] = g; p[2] = b; p[3] = 1.0f;
    };
    const uint32_t band = h / 4;
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            if (y < band) {  // neutral wedge, 2^-10 to 2^3 in 27 steps
                int s = int(x * 27 / w);
                float v = std::ldexp(s & 1 ? 0.70710678f : 0.5f, s / 2 - 9);
                put(x, y, v, v, v);
            } else if (y < 2 * band) {
                const uint16_t* c = patch[x * 12 / w];
                put(x, y, std::ldexp(float(c[0]), -16), std::ldexp(float(c[1]), -16), std::ldexp(float(c[2]), -16));
            } else if (y < 3 * band) {  // smooth colour ramps, some outside sRGB
                float u = float(x * 4096 / w) / 4096.f, v = float((y - 2 * band) * 4096 / band) / 4096.f;
                put(x, y, u * 1.25f - 0.0625f, v, (1.f - u) * 1.125f - 0.03125f);
            } else {  // small bright lights and hard edges on black
                float v = std::ldexp(1.f, -9);
                uint32_t cx = x % 64, cy = (y - 3 * band) % 48;
                if (cx >= 30 && cx < 34 && cy >= 22 && cy < 26) v = std::ldexp(1.f, int(x / 64) % 7 - 2);
                if (x >= w - w / 8) v = (x / 16) & 1 ? 0.75f : 0.03125f;
                put(x, y, v, v, v);
            }
        }
    return im;
}

// "<w> <h>\n" then 8-bit sRGB samples.
static bool photo(const std::string& path, Image& im) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    bool ok = std::fscanf(f, "%u %u", &im.w, &im.h) == 2 && std::fgetc(f) == '\n';
    std::vector<uint8_t> px(ok ? size_t(im.w) * im.h * 3 : 0);
    ok = ok && std::fread(px.data(), 1, px.size(), f) == px.size();
    std::fclose(f);
    if (!ok) return false;
    float lin[256];
    for (int i = 0; i < 256; ++i) {
        double v = i / 255.0;
        lin[i] = float(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
    }
    im.d.resize(size_t(im.w) * im.h * 4);
    for (size_t i = 0; i < size_t(im.w) * im.h; ++i) {
        for (int c = 0; c < 3; ++c) im.d[i * 4 + c] = lin[px[i * 3 + c]];
        im.d[i * 4 + 3] = 1.0f;
    }
    return true;
}

static std::string out_dir;
static FILE* index_file;

static void save(const std::string& name, const std::vector<float>& rgba, uint32_t w, uint32_t h) {
    std::vector<float> rgb(size_t(w) * h * 3);
    for (size_t i = 0; i < size_t(w) * h; ++i)
        for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = rgba[i * 4 + c];
    FILE* f = std::fopen((out_dir + "/" + name + ".f32").c_str(), "wb");
    if (!f || std::fwrite(rgb.data(), 4, rgb.size(), f) != rgb.size()) { std::perror(name.c_str()); std::exit(3); }
    std::fclose(f);
    std::fprintf(index_file, "%s %u %u\n", name.c_str(), w, h);
}

struct Case {
    std::string name;
    const Image* im;
    std::string recipe = "portra400_documentary";
    int grain = 0;
    float crop = 1.f, push = 0.f, halation = 1.f, grain_amount = 1.f, jpeg = 0.f;
    std::vector<int> modes = {CF_OUTPUT_SCANNER};
    bool transforms = false, density = true;
    int version = CF_RENDER_VERSION;
};

// ---- Grading cases. Built with exact fractions, like the pattern.

struct Grade {
    CFGradingOptions o;
    std::vector<CFMask> layers;
    std::vector<CFSegment> segments;
    std::vector<uint32_t> grid;
    CFMaskSet set{};
    Grade() { cf_grading_init_default(&o); o.enabled = 1; }
    // Every segment is listed in every cell of its own mask, which only costs time.
    void bind(const std::vector<int>& owner, uint32_t raster_w = 0, uint32_t raster_h = 0) {
        grid.assign(layers.size() * 256 + 1, 0);
        for (size_t m = 0; m < layers.size(); ++m)
            for (size_t c = 0; c < 256; ++c) {
                grid[m * 256 + c] = uint32_t(grid.size());
                for (size_t s = 0; s < segments.size(); ++s) if (owner[s] == int(m)) grid.push_back(uint32_t(s));
            }
        grid[layers.size() * 256] = uint32_t(grid.size());
        for (CFMask& m : layers) {
            if (m.kind < 5) continue;
            std::vector<uint32_t> words((size_t(raster_w) * raster_h + 3) / 4);
            auto* px = reinterpret_cast<uint8_t*>(words.data());
            for (uint32_t y = 0; y < raster_h; ++y)
                for (uint32_t x = 0; x < raster_w; ++x) px[y * raster_w + x] = uint8_t((x / 9 + y / 7) & 1 ? 255 : (x * 5 + y * 3) & 127);
            m.raster_offset = uint32_t(grid.size());
            m.raster_width = raster_w;
            m.raster_height = raster_h;
            grid.insert(grid.end(), words.begin(), words.end());
        }
        set = {layers.data(), segments.data(), grid.data(), uint32_t(layers.size()), uint32_t(segments.size()), uint32_t(grid.size())};
        o.masks = &set;
    }
};

static void set3(float* v, float a, float b, float c) { v[0] = a; v[1] = b; v[2] = c; }

static void add_masks(Grade& g) {
    auto mask = [&](float kind, float x, float y, float u, float v) -> CFMask& {
        CFMask m{};
        m.kind = kind; m.opacity = 1.f; m.feather = 0.5f; m.x = x; m.y = y; m.u = u; m.v = v; m.high = 1.f;
        m.tolerance = 0.125f; m.enabled = 1;
        g.layers.push_back(m);
        return g.layers.back();
    };
    { CFMask& m = mask(1, 0.f, 0.f, 0.25f, 0.5f); m.ev = -1.f; m.temp = 0.5f; }
    { CFMask& m = mask(2, 0.5f, 0.5f, 0.25f, 0.375f); m.inverse = 1.f; m.opacity = 0.75f; m.contrast = 0.5f; m.tint = -0.5f; }
    { CFMask& m = mask(3, 0, 0, 0, 0); m.low = 0.5f; m.high = 0.875f; m.highlights = -0.75f; m.saturation = 0.5f; }
    { CFMask& m = mask(4, 0, 0, 0, 0); m.red = 0.75f; m.green = 0.5f; m.blue = 0.375f; m.tolerance = 0.25f; m.saturation = -1.f; }
    { CFMask& m = mask(5, 0, 0, 0, 0); m.feather = 0.f; m.shadows = 0.75f; }
    { CFMask& m = mask(6, 0, 0, 0, 0); m.feather = 0.75f; m.ev = 0.5f; }
    { CFMask& m = mask(0, 0, 0, 0, 0); m.ev = 1.5f; }
    { CFMask& m = mask(2, 0.5f, 0.5f, 0.5f, 0.5f); m.ev = 2.f; m.enabled = 0; }
    g.segments = {{0.125f, 0.25f, 0.5f, 0.75f, 0.0625f, 0.5f, 1.f, 1}, {0.5f, 0.75f, 0.875f, 0.25f, 0.0625f, 0.5f, 1.f, 1},
                  {0.25f, 0.5f, 0.75f, 0.5f, 0.09375f, 0.f, -0.75f, 2}, {0.5f, 0.125f, 0.5f, 0.125f, 0.125f, 1.f, 0.5f, 3}};
    g.bind({6, 6, 6, 5}, 90, 66);
}

static std::vector<std::pair<std::string, Grade>> grades() {
    std::vector<std::pair<std::string, std::function<void(Grade&)>>> make = {
        {"off", [](Grade& g) { g.o.enabled = 0; }},
        {"neutral", [](Grade&) {}},
        {"tone", [](Grade& g) { auto& o = g.o; o.temp = 0.5f; o.tint = -0.25f; o.exposure_ev = 0.375f; o.contrast = 0.5f;
            o.highlights = -0.75f; o.shadows = 0.5f; o.whites = 0.75f; o.blacks = -0.5f; }},
        {"lift", [](Grade& g) { auto& o = g.o; o.temp = -0.75f; o.highlights = 1.f; o.whites = 1.f; o.exposure_ev = 1.f; o.contrast = -0.5f; }},
        {"colour", [](Grade& g) { g.o.vibrance = 0.75f; g.o.saturation = 0.5f; }},
        {"mute", [](Grade& g) { g.o.vibrance = -0.5f; g.o.saturation = -0.375f; }},
        {"wheels", [](Grade& g) { auto& o = g.o; set3(o.wheel_shadows, -0.5f, -0.25f, 0.25f); set3(o.wheel_midtones, 0.25f, 0.5f, -0.125f);
            set3(o.wheel_highlights, 0.75f, 0.25f, 0.125f); set3(o.tools.global_wheel, 0.125f, -0.25f, 0.0625f);
            o.tools.blending = 0.5f; o.tools.balance = -0.5f; }},
        {"hsl", [](Grade& g) { for (int i = 0; i < 8; ++i) { g.o.hsl_hue[i] = (i & 1 ? -1 : 1) * 0.5f;
            g.o.hsl_sat[i] = i * 0.25f - 0.875f; g.o.hsl_lum[i] = 0.75f - i * 0.1875f; } }},
        {"curves", [](Grade& g) { auto& o = g.o; o.curve_enabled = 1; o.tools.light_curve = 1.f;
            for (int i = 0; i < 256; ++i) { float v = i / 256.f; o.curve_luma[i] = v * v * (3.f - 2.f * v); o.curve_r[i] = v * (1.25f - 0.25f * v);
                o.curve_b[i] = 0.0625f + 0.875f * v; o.light_lut[i] = v * (0.75f + 0.25f * v); } }},
        {"point", [](Grade& g) { auto& t = g.o.tools; t.point_h = 25.f; t.point_s = 0.5f; t.point_l = 0.5f; t.range_h = 60.f; t.range_s = 0.75f;
            t.range_l = 0.75f; t.shift_h = 0.5f; t.shift_s = -0.5f; t.shift_l = 0.25f; }},
        {"detail", [](Grade& g) { auto& t = g.o.tools; t.texture = 0.75f; t.clarity = 0.5f; t.dehaze = 0.375f; t.sharpen = 0.75f;
            t.luma_nr = 0.25f; t.chroma_nr = 0.75f; }},
        {"soften", [](Grade& g) { auto& t = g.o.tools; t.texture = -0.5f; t.clarity = -0.75f; t.dehaze = -0.5f; t.luma_nr = 1.f; }},
        {"vignette", [](Grade& g) { auto& o = g.o; o.vignette_amount = -0.75f; o.tools.vignette_mid = 0.25f; o.tools.vignette_round = 0.5f;
            o.tools.vignette_protect = 0.75f; }},
        {"flash", [](Grade& g) { g.o.tools.flash_amount = 0.75f; g.o.tools.flash_falloff = 0.5f; g.o.vignette_amount = 0.5f; g.o.tools.vignette_round = -0.5f; }},
        {"mist", [](Grade& g) { auto& t = g.o.tools; t.mist_amount = 0.75f; t.mist_radius = 0.25f; t.mist_threshold = 0.25f; t.mist_warmth = 0.5f; }},
        {"mistwide", [](Grade& g) { auto& t = g.o.tools; t.mist_amount = 1.f; t.mist_radius = 1.f; t.mist_threshold = 0.f; t.mist_warmth = -0.75f; }},
        {"masks", [](Grade& g) { add_masks(g); }},
    };
    for (int d : {1, 2, 3, 4, 5, 6, 7, 34, 36})  // previews of single steps and of masks 2 and 4
        make.push_back({"diag" + std::to_string(d), [d](Grade& g) {
            auto& o = g.o;
            o.temp = 0.5f; o.contrast = 0.25f; o.saturation = 0.25f; o.curve_enabled = 1; o.vignette_amount = -0.5f;
            for (int i = 0; i < 256; ++i) o.curve_luma[i] = i / 256.f * (0.5f + i / 512.f);
            o.tools.sharpen = 0.5f; o.tools.point_h = 25.f; o.tools.point_s = o.tools.point_l = 0.5f;
            o.tools.range_h = 60.f; o.tools.range_s = o.tools.range_l = 0.75f; o.tools.mist_amount = 0.5f;
            add_masks(g);
            o.tools.diagnostic = float(d);
        }});
    std::vector<std::pair<std::string, Grade>> out;
    out.reserve(make.size());  // mask pointers refer to the element itself
    for (auto& [n, f] : make) { out.emplace_back(n, Grade{}); f(out.back().second); }
    return out;
}

// Row 0 holds the R, G and B bins, row 1 luma, row 2 the pixel count and the clipped percentages.
static void save_hist(const std::string& name, const CFHistogramData& h) {
    std::vector<float> d(256 * 3 * 4);
    for (int i = 0; i < 256; ++i) {
        d[i * 4] = float(h.r[i]); d[i * 4 + 1] = float(h.g[i]); d[i * 4 + 2] = float(h.b[i]);
        d[(256 + i) * 4] = float(h.luma[i]);
    }
    d[512 * 4] = float(h.total_pixels); d[512 * 4 + 1] = h.shadow_clip_pct; d[512 * 4 + 2] = h.highlight_clip_pct;
    save(name + ".hist", d, 256, 3);
}

static CFDevelopOptions develop_options(int grain) {
    CFDevelopOptions o{};
    o.format_width_mm = 36.f; o.crop_fraction = 1.f; o.enable_grain = grain; o.seed = 202;
    return o;
}

template<class T> static std::vector<float> unpack(const std::vector<T>& v) {
    std::vector<float> f(v.size());
    for (size_t i = 0; i < v.size(); ++i) f[i] = float(v[i]) / float(T(~T(0)));
    return f;
}

// Grading, histograms, soft proofs, the ungraded original and tiled export.
static int extra_cases(CFEngineRef eng, const std::string& filter, const Image& small, const Image& street, const Image& full) {
    char err[512] = "";
    int bad = 0;
    auto wanted = [&](const std::string& n) { return n.find(filter) != std::string::npos; };
    auto report = [&](const std::string& n, int rc, double ms) {
        std::printf("%-44s rc=%d %.1f ms\n", n.c_str(), rc, ms);
        std::fflush(stdout);
        bad += rc != 0;
    };
    auto all = grades();
    // v8 is wide gamut, v7 perceptual sRGB, v5 the older colour maths.
    for (int version : {8, 7, 5})
        for (const Image* im : {&small, &street}) {
            const std::string base = (version == 8 ? std::string("grade") : "v" + std::to_string(version) + "_grade") + (im == &small ? "_pattern_" : "_street_");
            if (im == &street && version == 7) continue;
            CFDevelopOptions o = develop_options(0);
            CFDarkroomOptions d{};
            const size_t n = size_t(im->w) * im->h * 4;
            std::vector<float> px(n);
            bool ready = false;
            for (auto& [gname, g] : all) {
                const std::string name = base + gname;
                if (!wanted(name)) continue;
                int rc = 0;
                if (!ready) {
                    cf_engine_set_source(eng, version, 0.f);
                    rc = cf_engine_load_recipe(eng, "portra400_documentary", err, sizeof err);
                    if (!rc) rc = cf_engine_develop_negative(eng, im->d.data(), im->w, im->h, &o, nullptr);
                    if (!rc) rc = cf_engine_output_darkroom(eng, &d, nullptr, nullptr, nullptr);
                    ready = !rc;
                }
                CFHistogramData h{}, h2{};
                double ms = 0;
                if (!rc) rc = cf_engine_apply_grading(eng, &g.o, px.data(), &h, &ms);
                for (float v : px) if (!std::isfinite(v)) rc = rc ? rc : 99;
                if (!rc) { save(name + ".mode0", px, im->w, im->h); save_hist(name, h); }
                if (!rc) rc = cf_engine_compute_histogram(eng, g.o.enabled, &h2, nullptr);
                if (!rc && std::memcmp(&h, &h2, sizeof h)) rc = 98;
                if (!rc && version == 8 && gname == "tone")
                    for (int p = 1; !rc && p <= 4; ++p) {
                        rc = cf_engine_output_transform_hist(eng, 1, CF_COLOR_SPACE_DISPLAY_P3, CFSoftProofMode(p), px.data(), &h, nullptr);
                        if (!rc) { save(name + ".proof" + std::to_string(p), px, im->w, im->h); save_hist(name + ".proof" + std::to_string(p), h); }
                    }
                report(name, rc, ms);
            }
        }

    Grade mix;  // reads neighbours, positions and masks, so tile seams would show
    mix.o.temp = 0.25f; mix.o.contrast = 0.25f; mix.o.vignette_amount = -0.5f;
    mix.o.tools.clarity = 0.5f; mix.o.tools.sharpen = 0.5f; mix.o.tools.mist_amount = 0.5f; mix.o.tools.mist_radius = 0.25f;
    mix.o.tools.mist_threshold = 0.25f; mix.o.tools.flash_amount = 0.25f;
    add_masks(mix);
    const uint32_t w = full.w, h = full.h;
    const size_t n = size_t(w) * h * 4;
    CFDarkroomOptions scan{}, paper{};
    paper.output_mode = CF_OUTPUT_RA4_GLOSSY;
    for (int version : {8, 5}) {
        const std::string v = version == 8 ? "" : "v5_";
        auto start = [&] { cf_engine_set_source(eng, version, 0.f); return cf_engine_load_recipe(eng, "portra400_documentary", err, sizeof err); };
        for (int grain : {0, 1}) {
            const std::string name = v + "tiled" + (grain ? "_grain" : "");
            if (!wanted(name)) continue;
            CFDevelopOptions o = develop_options(grain);
            std::vector<float> px(n);
            double ms = 0;
            int rc = start();
            if (!rc) rc = cf_engine_render_tiled(eng, full.d.data(), w, h, 512, &o, &scan, px.data(), &ms);
            if (!rc) save(name + ".display", px, w, h);
            // One tile holds the whole picture: the same path without seams.
            if (!rc) rc = cf_engine_render_tiled(eng, full.d.data(), w, h, 2048, &o, &scan, px.data(), nullptr);
            if (!rc) save(name + ".whole", px, w, h);
            if (!rc) rc = cf_engine_render_tiled_graded(eng, full.d.data(), w, h, 512, &o, &paper, &mix.o, px.data(), nullptr);
            if (!rc) save(name + ".graded", px, w, h);
            if (!rc) rc = cf_engine_render_tiled_graded(eng, full.d.data(), w, h, 2048, &o, &paper, &mix.o, px.data(), nullptr);
            if (!rc) save(name + ".gradedwhole", px, w, h);
            report(name, rc, ms);
        }
        if (wanted(v + "packed")) {
            CFDevelopOptions o = develop_options(0);
            std::vector<uint8_t> p8(n);
            std::vector<uint16_t> p16(n);
            int rc = start();
            if (!rc) rc = cf_engine_render_packed(eng, full.d.data(), w, h, 512, &o, &scan, nullptr, p8.data(), 8, n);
            if (!rc) save(v + "packed.bits8", unpack(p8), w, h);
            if (!rc) rc = cf_engine_render_packed_ex(eng, full.d.data(), w, h, 512, &o, &scan, &mix.o, CF_COLOR_SPACE_DISPLAY_P3, p16.data(), 16, n * 2);
            if (!rc) save(v + "packed.bits16", unpack(p16), w, h);
            if (!rc && cf_engine_render_packed(eng, full.d.data(), w, h, 512, &o, &scan, nullptr, p8.data(), 8, n - 1) != -1) rc = 97;
            report(v + "packed", rc, 0);
        }
        if (wanted(v + "original")) {
            int rc = start();
            std::vector<uint16_t> p16(n);
            for (int raw : {0, 1}) {
                const std::string name = v + "original" + (raw ? "_raw" : "");
                if (!rc) rc = cf_engine_render_original_packed(eng, full.d.data(), w, h, 512, raw, 1.25f, &mix.o, p16.data(), 16, n * 2);
                if (!rc) save(name + ".bits16", unpack(p16), w, h);
                if (!rc) rc = cf_engine_render_original_packed_ex(eng, full.d.data(), w, h, 512, raw, 1.25f, nullptr, CF_COLOR_SPACE_ADOBE_RGB, p16.data(), 16, n * 2);
                if (!rc) save(name + ".adobe16", unpack(p16), w, h);
            }
            report(v + "original", rc, 0);
        }
    }
    if (wanted("metering")) {
        // Whole photos and darkened copies, which take the night branch.
        std::vector<float> d;
        for (const Image* im : {&small, &street, &full})
            for (float k : {1.f, 0.25f, 0.03125f, 0.0078125f}) {
                Image c = *im;
                for (float& f : c.d) f *= k;
                for (int raw : {0, 1}) {
                    d.push_back(cf_compute_scene_metering_ev(c.d.data(), c.w, c.h, raw));
                    d.push_back(cf_compute_scene_metering_ev_v1(c.d.data(), c.w, c.h, raw));
                }
                d.push_back(cf_measure_jpeg_strength("a.JPG", c.d.data(), c.w, c.h));
                d.push_back(cf_measure_jpeg_strength("a.dng", c.d.data(), c.w, c.h));
                d.push_back(0.f); d.push_back(0.f);
            }
        save("metering.values", d, uint32_t(d.size() / 4), 1);
        report("metering", 0, 0);
    }
    return bad;
}

int main(int argc, char** argv) {
    if (argc < 5) return std::fprintf(stderr, "usage: golden shaders recipes tests out [filter]\n"), 2;
    const std::string tests = argv[3], filter = argc > 5 ? argv[5] : "";
    out_dir = argv[4];
    char err[512] = "";
    CFEngineRef eng = cf_engine_create(argv[1], argv[2], err, sizeof err);
    if (!eng) return std::fprintf(stderr, "create: %s\n", err), 1;
    std::printf("GPU: %s\n", cf_engine_gpu_name(eng));
    index_file = std::fopen((out_dir + "/index.txt").c_str(), "w");
    if (!index_file) return std::perror("index"), 1;

    Image pat = pattern(640, 448), small = pattern(216, 128), room, street, full;
    if (!photo(tests + "/room.rgb8", room) || !photo(tests + "/street.rgb8", street) || !photo(tests + "/full.rgb8", full))
        return std::fprintf(stderr, "test photos missing in %s\n", tests.c_str()), 1;

    std::vector<Case> cases = {
        {.name = "pattern", .im = &pat, .modes = {0, 1, 2, 3, 4, 5}, .transforms = true},
        {.name = "pattern_fine", .im = &pat, .crop = 0.1f},
        {.name = "pattern_push", .im = &pat, .push = 1.5f, .halation = 1.8f},
        {.name = "room", .im = &room, .modes = {0, 1}},
        {.name = "room_jpeg", .im = &room, .jpeg = 0.8f},
        {.name = "room_grain", .im = &room, .grain = 1},
        {.name = "street", .im = &street, .modes = {0, 1}},
        {.name = "street_grain", .im = &street, .grain = 1, .crop = 0.35f},
        {.name = "full_grain", .im = &full, .grain = 1, .density = false},
    };
    if (FILE* f = std::fopen((tests + "/recipes.txt").c_str(), "r")) {
        char id[128];
        while (std::fscanf(f, "%127s", id) == 1)
            cases.push_back({.name = std::string("stock_") + id, .im = &small, .recipe = id, .modes = {0, 1, 2, 3, 4, 5}});
        std::fclose(f);
    }

    // Saved edits keep the look of the version they were made with.
    for (int v = 1; v < CF_RENDER_VERSION; ++v)
        for (const char* id : {"portra400_documentary", "portra400_documentary_statusm1", "gold200_vintage", "pro400h_airy", "ektar100_vivid", "velvia50_slide", "trix400_bw", "vision3_500t"})
            for (float jpeg : {0.f, 0.75f}) {
                if (jpeg > 0 && v < 4) continue;
                const std::string n = "v" + std::to_string(v) + "_" + id + (jpeg > 0 ? "_jpeg" : "");
                cases.push_back({.name = n, .im = &small, .recipe = id, .jpeg = jpeg, .modes = {0, 1, 2, 3, 4, 5}, .version = v});
                if (v > 4 && jpeg == 0) cases.push_back({.name = n + "_grain", .im = &small, .recipe = id, .grain = 1, .modes = {0}, .version = v});
            }

    int bad = 0;
    for (const Case& c : cases) {
        if (c.name.find(filter) == std::string::npos) continue;
        const uint32_t w = c.im->w, h = c.im->h;
        const size_t n = size_t(w) * h * 4;
        std::vector<float> dens(n), dens2(n), srgb(n), lin(n), disp(n);
        CFDevelopOptions o{};
        o.format_width_mm = 36.f;
        o.crop_fraction = c.crop;
        o.push_stops = c.push;
        o.enable_grain = c.grain;
        o.seed = 202;
        o.optics_flags = CF_OPTICS_FLAG_GRAIN_AMOUNT | CF_OPTICS_FLAG_HALATION_AMOUNT;
        o.grain_amount = c.grain_amount;
        o.halation_amount = c.halation;
        double ms = 0, ms2 = 0;
        cf_engine_set_source(eng, c.version, c.jpeg);
        int rc = cf_engine_load_recipe(eng, c.recipe.c_str(), err, sizeof err);
        if (rc) std::fprintf(stderr, "%s: %s\n", c.name.c_str(), err);
        // Twice: the result must not depend on what ran before.
        if (!rc) rc = cf_engine_develop_negative(eng, c.im->d.data(), w, h, &o, &ms);
        if (!rc) rc = cf_engine_read_cached_density(eng, dens.data());
        if (!rc) rc = cf_engine_develop_negative(eng, c.im->d.data(), w, h, &o, &ms);
        if (!rc) rc = cf_engine_read_cached_density(eng, dens2.data());
        size_t nans = 0;
        for (float v : dens) nans += !std::isfinite(v);
        const bool same = !std::memcmp(dens.data(), dens2.data(), n * 4);
        if (!rc && c.density) save(c.name + ".density", dens, w, h);
        for (int m : c.modes) {
            if (rc) break;
            CFDarkroomOptions d{};
            d.output_mode = m;
            rc = cf_engine_output_darkroom(eng, &d, srgb.data(), lin.data(), &ms2);
            for (float v : srgb) nans += !std::isfinite(v);
            if (!rc) save(c.name + ".mode" + std::to_string(m), srgb, w, h);
            for (int s = 0; !rc && c.transforms && m == 0 && s < 6; ++s) {
                rc = cf_engine_output_transform(eng, 0, CFColorSpace(s), CF_SOFT_PROOF_NONE, disp.data(), nullptr);
                if (!rc) save(c.name + ".space" + std::to_string(s), disp, w, h);
            }
            if (!rc && c.im == &full) {
                rc = cf_engine_output_transform(eng, 0, CF_COLOR_SPACE_SRGB, CF_SOFT_PROOF_NONE, disp.data(), nullptr);
                if (!rc) save(c.name + ".display", disp, w, h);
            }
        }
        std::printf("%-44s rc=%d develop %.1f ms, print %.1f ms%s%s\n", c.name.c_str(), rc, ms, ms2,
                    same ? "" : "  NOT REPEATABLE", nans ? "  NOT FINITE" : "");
        std::fflush(stdout);
        bad += rc != 0 || !same || nans;
    }
    bad += extra_cases(eng, filter, small, street, full);
    std::fclose(index_file);
    cf_engine_destroy(eng);
    return bad ? 1 : 0;
}
