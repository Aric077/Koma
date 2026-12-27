// Draws film borders, date stamps, mounts, diptychs and contact sheets without the app.
// frame_test photo.jpg out.png '{"filmBorder":1,...}'   writes the framed photo (.tif: 16 bits)
// frame_test check                                      exact checks of the canvas and of the layouts
#include "foundation.hpp"
#include "frame.hpp"
#include <objbase.h>

static int bad = 0;
static void expect(bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++bad; }
static CGImageRef noise(size_t w, size_t h, int bits, ColorName space) {
    void* p = malloc(w * h * size_t(bits) / 2); uint32_t s = 7;
    for (size_t i = 0; i < w * h * 4; ++i) { s = s * 1664525 + 1013904223; if (bits == 16) static_cast<uint16_t*>(p)[i] = uint16_t(s >> 16); else static_cast<uint8_t*>(p)[i] = uint8_t(s >> 24); }
    return new CGImage{w, h, bits, space, std::shared_ptr<void>(p, free)};
}
static int at(CGImageRef m, size_t x, size_t y, int k) { const size_t i = (y * m->w + x) * 4 + size_t(k); return m->bits == 16 ? static_cast<uint16_t*>(m->pixels.get())[i] : static_cast<uint8_t*>(m->pixels.get())[i]; }
static CFFilmFrameOptions options(const std::string& json) {
    CFFilmFrameOptions o; cf_parse_film_frame_options(NSJSONSerialization::JSONObjectWithData_options(make_data(json), 0), S("2026-12-27"), S("frame.jpg"), &o, dict({{S("camera"), S("Nikon FM2")}, {S("lens"), S("Nikkor 50mm f/1.4")}, {S("focal"), S("50mm")}, {S("aperture"), S("f/2.0")}, {S("shutter"), S("1/250s")}, {S("iso"), S("ISO 400")}, {S("date"), S("2026.12.27")}}));
    return o;
}
static int check() {
    static const ColorName spaces[] = {kCGColorSpaceSRGB, kCGColorSpaceDisplayP3, kCGColorSpaceAdobeRGB1998, kCGColorSpaceROMMRGB};
    // Every frame keeps the photo's own pixels, at both depths and in every space.
    for (const char* style : {"\"filmBorder\":1,\"formatMm\":18", "\"filmBorder\":1,\"formatMm\":36", "\"filmBorder\":1,\"formatMm\":56", "\"filmBorder\":1,\"formatMm\":100", "\"mount\":{\"style\":\"blur\",\"mode\":\"full\"}",
             "\"mount\":{\"style\":\"gallery\",\"mode\":\"full\"}", "\"mount\":{\"style\":\"gear\",\"mode\":\"full\"}", "\"mount\":{\"style\":\"palette\",\"mode\":\"full\"}", "\"mount\":{\"style\":\"instant\",\"mode\":\"compact\"}", "\"mount\":{\"style\":\"film\",\"mode\":\"full\",\"ratio\":\"1:1\"}"})
        for (int n = 0; n < 4; ++n) {
            const int bits = n & 1 ? 16 : 8; CGImageRef m = noise(n & 2 ? 600 : 401, n & 2 ? 400 : 603, bits, spaces[n]); const CFFilmFrameOptions o = options(std::string("{") + style + "}");
            CFFrameInset in; CGImageRef f = cf_apply_film_frame(m, o, bits == 16, &in); const CGSize e = cf_frame_extent({double(m->w), double(m->h)}, o); const size_t x0 = size_t(std::lround(in.left * double(f->w))), y0 = size_t(std::lround(in.top * double(f->h)));
            bool ok = f->space == m->space && f->bits == bits && size_t(e.width) == f->w && size_t(e.height) == f->h && f->w * f->h > m->w * m->h && x0 + m->w <= f->w && y0 + m->h <= f->h;
            const size_t edge = 12; for (size_t y = edge; ok && y < m->h - edge; ++y) for (size_t x = edge; x < m->w - edge; ++x) for (int k = 0; k < 3; ++k) if (at(f, x0 + x, y0 + y, k) != at(m, x, y, k)) ok = false;
            if (!ok) printf("     %s, %d bits, space %d: %zux%zu\n", style, bits, spaces[n], f->w, f->h);
            if (n == 3 || !ok) expect(ok, style);
            CGImageRelease(f); CGImageRelease(m);
        }
    // Coverage: a rectangle with fractional sides, and a circle.
    CGContextRef c = CGBitmapContextCreate(nullptr, 100, 100, 16, 0, CGColorSpaceCreateWithName(kCGColorSpaceSRGB), 0);
    CGContextSetRGBFillColor(c, 1, 1, 1, 1); CGContextFillRect(c, CGRectMake(10.25, 20.5, 30, 40)); CGImageRef r = CGBitmapContextCreateImage(c); double sum = 0; for (size_t y = 0; y < 100; ++y) for (size_t x = 0; x < 100; ++x) sum += at(r, x, y, 0) / 65535.;
    expect(std::fabs(sum - 1200) < .05 && std::abs(at(r, 10, 60, 0) - 49151) < 3 && at(r, 9, 60, 0) == 0, "fractional rectangle"); CGContextRelease(c); CGImageRelease(r);
    c = CGBitmapContextCreate(nullptr, 100, 100, 16, 0, CGColorSpaceCreateWithName(kCGColorSpaceSRGB), 0); CGContextSetRGBFillColor(c, 1, 1, 1, 1); CGContextFillEllipseInRect(c, CGRectMake(10, 10, 80, 80)); r = CGBitmapContextCreateImage(c);
    sum = 0; for (size_t y = 0; y < 100; ++y) for (size_t x = 0; x < 100; ++x) sum += at(r, x, y, 0) / 65535.; expect(std::fabs(sum / (3.14159265 * 1600) - 1) < .003, "circle"); CGContextRelease(c); CGImageRelease(r);
    // A shadow keeps the light it takes away: its sum is the area of the shape.
    c = CGBitmapContextCreate(nullptr, 400, 400, 16, 0, CGColorSpaceCreateWithName(kCGColorSpaceSRGB), 0); CGColorValue white{1, 1, 1, 1}; CGContextSetShadowWithColor(c, {0, 0}, 40, &white); CGContextSetRGBFillColor(c, 0, 0, 0, 1); CGContextFillRect(c, CGRectMake(150, 150, 100, 100)); r = CGBitmapContextCreateImage(c);
    const double middle = at(r, 249, 200, 0), outside = at(r, 250, 200, 0) / 65535., far1 = at(r, 270, 200, 0) / 65535.; expect(middle == 0 && std::fabs(outside - .49) < .02 && std::fabs(far1 - .154) < .01, "shadow profile"); CGContextRelease(c); CGImageRelease(r);
    // sRGB inks are converted into the space of the photo.
    c = CGBitmapContextCreate(nullptr, 4, 4, 16, 0, CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3), 0); CGContextSetRGBFillColor(c, 1, 0, 0, 1); CGContextFillRect(c, CGRectMake(0, 0, 4, 4)); r = CGBitmapContextCreateImage(c);
    expect(std::fabs(at(r, 1, 1, 0) / 65535. - .9175) < .001 && std::fabs(at(r, 1, 1, 1) / 65535. - .2003) < .001 && std::fabs(at(r, 1, 1, 2) / 65535. - .1386) < .001, "sRGB red in Display P3"); CGContextRelease(c); CGImageRelease(r);
    // Paired and collected prints.
    CGImageRef a = noise(300, 400, 8, kCGColorSpaceDisplayP3), b = noise(500, 400, 8, kCGColorSpaceDisplayP3);
    for (int s = 0; s < 3; ++s) { CGImageRef d = cf_compose_half_frame_diptych(a, b, options("{}"), false, .022, s, true); expect(d && d->w > 600 && d->h > 400, "diptych"); CGImageRelease(d); }
    id items = arr({}); for (int i = 0; i < 9; ++i) items->addObject(dict({{S("image"), image_id(i & 1 ? a : b)}, {S("formatMm"), num(i % 3 ? 36 : 100)}, {S("frameNum"), num(i + 1)}, {S("label"), S("TEST")}}));
    for (int t = 0; t < 3; ++t) { CGImageRef s = cf_render_contact_sheet(items, S("TEST"), t, t == 1); expect(s && s->w > 2000 && s->bits == (t == 1 ? 16 : 8), "contact sheet"); CGImageRelease(s); }
    // HEIC: a slow ramp keeps more than 256 levels, and colours survive.
    auto* px = static_cast<uint16_t*>(malloc(1536 * 700 * 8)); for (size_t y = 0; y < 700; ++y) for (size_t x = 0; x < 1536; ++x) { auto* p = px + (y * 1536 + x) * 4; p[0] = p[1] = p[2] = uint16_t(12000 + x * 26); if (y > 500) { p[0] = 50000; p[1] = 20000; p[2] = uint16_t(9000 + y * 10); } p[3] = 65535; }
    CGImageRef ramp = new CGImage{1536, 700, 16, kCGColorSpaceDisplayP3, std::shared_ptr<void>(px, free)}; int bits = 0; id heic = encode_image(ramp, "heic", .95, {}, false, &bits); expect(bool(heic), "HEIC encoder");
    if (heic) { CGImageRef back = image_from_data(heic, 0); std::set<int> levels; double error = 0; for (size_t x = 0; x < 1536; ++x) { levels.insert(at(back, x, 100, 1)); for (size_t y : {100, 600}) for (int k = 0; k < 3; ++k) error = std::max(error, std::abs(at(back, x, y, k) - at(ramp, x, y, k)) / 257.); }
        printf("     %d bits, %zu levels in the ramp, largest error %.2f of 255\n", bits, levels.size(), error); expect(back->w == 1536 && back->h == 700 && error < 4, "HEIC colours"); }
    CGImageRelease(a); CGImageRelease(b); return bad ? 1 : 0;
}
static bool save(CGImageRef m, const std::string& path) { const bool tiff = path.ends_with(".tif"), heic = path.ends_with(".heic"); int bits = 0; id d = encode_image(m, tiff ? "tiff16" : heic ? "heic" : path.ends_with(".jpg") ? "jpg" : "png", .95, {}, getenv("HDR") != nullptr, &bits); printf("%d bits\n", bits); return d && d->writeToFile_atomically(S(path), true); }
int main(int n, char** v) {
    SetConsoleOutputCP(CP_UTF8); CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (n > 1 && !strcmp(v[1], "check")) return check();
    if (n < 4) return 2;
    const std::string out = v[2]; const bool deep = out.ends_with(".tif") || out.ends_with(".heic"); CGImageRef m = image_from_file(v[1], 0), out8; if (!m) return 3;
    if (!deep) { CGContextRef c = CGBitmapContextCreate(nullptr, m->w, m->h, 8, 0, &m->space, 0); CGContextDrawImage(c, CGRectMake(0, 0, double(m->w), double(m->h)), m); out8 = CGBitmapContextCreateImage(c); CGContextRelease(c); m = out8; }
    const auto start = std::chrono::steady_clock::now(); CGImageRef f;
    if (std::string(v[3]).starts_with("diptych")) f = cf_compose_half_frame_diptych(m, m, options("{}"), deep, .022, v[3][7] - '0', true);
    else if (std::string(v[3]).starts_with("sheet")) { id items = arr({}); for (int i = 0; i < 11; ++i) items->addObject(dict({{S("image"), image_id(m)}, {S("formatMm"), num(i % 4 == 3 ? 100 : i % 4 == 2 ? 56 : i % 4 ? 18 : 36)}, {S("label"), S("KODAK PORTRA 400")}})); f = cf_render_contact_sheet(items, nullptr, v[3][5] - '0', deep); }
    else f = cf_apply_film_frame(m, options(v[3]), deep, nullptr);
    printf("%zux%zu -> %zux%zu, %.0f ms\n", m->w, m->h, f->w, f->h, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    return save(f, out) ? 0 : 4;
}
