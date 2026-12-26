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
};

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
            cases.push_back({.name = std::string("stock_") + id, .im = &small, .recipe = id, .modes = {0, 1}});
        std::fclose(f);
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
        cf_engine_set_source(eng, CF_RENDER_VERSION, c.jpeg);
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
    std::fclose(index_file);
    cf_engine_destroy(eng);
    return bad ? 1 : 0;
}
