#include "graphics.hpp"
#include <objbase.h>
using std::max; using std::min;
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")
#undef __attribute__
namespace gp = Gdiplus;

const id kCGImageSourceCreateThumbnailFromImageAlways = S("always"), kCGImageSourceCreateThumbnailWithTransform = S("transform"), kCGImageSourceThumbnailMaxPixelSize = S("edge"),
    kCGImagePropertyPixelWidth = S("PixelWidth"), kCGImagePropertyPixelHeight = S("PixelHeight"), kCGImagePropertyProfileName = S("ProfileName");
CGImageSourceRef CGImageSourceCreateWithURL(const id& url, std::nullptr_t) { return NSFileManager::defaultManager()->isReadableFileAtPath(url) ? new CGImageSource{url->str, nullptr} : nullptr; }
CGImageSourceRef CGImageSourceCreateWithData(const id& data, std::nullptr_t) { return data->length() ? new CGImageSource{{}, data} : nullptr; }
CGImageRef CGImageSourceCreateThumbnailAtIndex(CGImageSourceRef s, size_t, const id& o) { const int edge = o[kCGImageSourceThumbnailMaxPixelSize]->intValue(); return s->data ? image_from_data(s->data, edge) : image_from_file(s->path, edge); }
CGImageRef CGImageSourceCreateImageAtIndex(CGImageSourceRef s, size_t, std::nullptr_t) { return s->data ? image_from_data(s->data, 0) : image_from_file(s->path, 0); }
id CGImageSourceCopyPropertiesAtIndex(CGImageSourceRef s, size_t, std::nullptr_t) {
    const Exif e = read_exif(s->path);
    return e.width ? dict({{kCGImagePropertyPixelWidth, num(e.width)}, {kCGImagePropertyPixelHeight, num(e.height)}, {kCGImagePropertyProfileName, S(image_profile_name(s->path))}}) : id();
}

struct CGContext {
    size_t w, h; ColorName space; std::vector<uint8_t> own; uint8_t* px;
    std::unique_ptr<gp::Bitmap> bitmap; std::unique_ptr<gp::Graphics> g;
    gp::Color fill, stroke; double line = 1; std::vector<std::vector<gp::PointF>> path;
    // GDI+ keeps blue first, so red and blue are exchanged in every colour instead of in the pixels.
    static gp::Color color(double r, double g, double b, double a) { auto v = [](double x) { return BYTE(std::lround(std::clamp(x, 0., 1.) * 255)); }; return {v(a), v(b), v(g), v(r)}; }
    gp::Graphics& draw() {
        if (!g) {
            static const ULONG_PTR token = [] { ULONG_PTR t = 0; gp::GdiplusStartupInput in; gp::GdiplusStartup(&t, &in, nullptr); return t; }(); (void)token;
            bitmap = std::make_unique<gp::Bitmap>(INT(w), INT(h), INT(w * 4), PixelFormat32bppRGB, px); g = std::make_unique<gp::Graphics>(bitmap.get());
            g->SetSmoothingMode(gp::SmoothingModeAntiAlias); g->SetTextRenderingHint(gp::TextRenderingHintAntiAlias); g->SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        }
        return *g;
    }
    float flip(double y) const { return float(double(h) - y); }
};
CGContextRef CGBitmapContextCreate(void* data, size_t w, size_t h, int, size_t, CGColorSpaceRef space, int) {
    auto* c = new CGContext{w, h, *space};
    if (!data) { c->own.assign(w * h * 4, 0); data = c->own.data(); }
    c->px = static_cast<uint8_t*>(data); return c;
}
void CGContextRelease(CGContextRef c) { if (c) { c->g.reset(); c->bitmap.reset(); delete c; } }
CGImageRef CGBitmapContextCreateImage(CGContextRef c) {
    if (c->g) c->g->Flush(gp::FlushIntentionSync);
    auto* p = static_cast<uint8_t*>(malloc(c->w * c->h * 4)); if (!p) return nullptr;
    memcpy(p, c->px, c->w * c->h * 4); for (size_t i = 3; i < c->w * c->h * 4; i += 4) p[i] = 255;
    return new CGImage{c->w, c->h, 8, c->space, std::shared_ptr<void>(p, free)};
}
void CGContextDrawImage(CGContextRef c, CGRect r, CGImageRef image) {
    if (c->g) c->g->Flush(gp::FlushIntentionSync);
    const long w = std::lround(r.size.width), h = std::lround(r.size.height), x0 = std::lround(r.origin.x), y0 = std::lround(double(c->h) - r.origin.y - r.size.height);
    if (w < 1 || h < 1) return;
    CGImageRef m = convert_image(image, size_t(w), size_t(h), c->space); if (!m) return;
    for (long y = std::max(0l, -y0); y < h && y + y0 < long(c->h); ++y) for (long x = std::max(0l, -x0); x < w && x + x0 < long(c->w); ++x) {
        uint8_t* d = c->px + (size_t(y + y0) * c->w + size_t(x + x0)) * 4; const size_t at = (size_t(y) * size_t(w) + size_t(x)) * 4;
        if (m->bits == 16) { auto* s = static_cast<const uint16_t*>(m->pixels.get()) + at; for (int i = 0; i < 3; ++i) d[i] = uint8_t((s[i] + 128) / 257); }
        else memcpy(d, static_cast<const uint8_t*>(m->pixels.get()) + at, 3);
        d[3] = 255;
    }
    CGImageRelease(m);
}
void CGContextSetRGBFillColor(CGContextRef c, double r, double g, double b, double a) { c->fill = CGContext::color(r, g, b, a); }
void CGContextSetRGBStrokeColor(CGContextRef c, double r, double g, double b, double a) { c->stroke = CGContext::color(r, g, b, a); }
void CGContextSetLineWidth(CGContextRef c, double w) { c->line = w; }
void CGContextFillRect(CGContextRef c, CGRect r) { gp::SolidBrush b(c->fill); c->draw().FillRectangle(&b, float(r.origin.x), c->flip(r.origin.y + r.size.height), float(r.size.width), float(r.size.height)); }
void CGContextBeginPath(CGContextRef c) { c->path.clear(); }
void CGContextMoveToPoint(CGContextRef c, double x, double y) { c->path.push_back({{float(x), c->flip(y)}}); }
void CGContextAddLineToPoint(CGContextRef c, double x, double y) { c->path.back().push_back({float(x), c->flip(y)}); }
void CGContextStrokePath(CGContextRef c) { gp::Pen pen(c->stroke, float(c->line)); for (auto& p : c->path) c->draw().DrawLines(&pen, p.data(), INT(p.size())); c->path.clear(); }
CGImageRef CGImageCreateWithImageInRect(CGImageRef m, CGRect r) {
    const size_t x0 = size_t(std::clamp(r.origin.x, 0., double(m->w))), y0 = size_t(std::clamp(r.origin.y, 0., double(m->h)));
    const size_t w = std::min(size_t(r.size.width), m->w - x0), h = std::min(size_t(r.size.height), m->h - y0), step = size_t(m->bits / 2);
    if (!w || !h) return nullptr;
    auto* out = static_cast<uint8_t*>(malloc(w * h * step)); if (!out) return nullptr;
    for (size_t y = 0; y < h; ++y) memcpy(out + y * w * step, static_cast<const uint8_t*>(m->pixels.get()) + ((y + y0) * m->w + x0) * step, w * step);
    return new CGImage{w, h, m->bits, m->space, std::shared_ptr<void>(out, free)};
}
static gp::Font* mono(CGContextRef c, double size, bool bold) { c->draw(); return new gp::Font(L"Consolas", float(size), bold ? gp::FontStyleBold : gp::FontStyleRegular, gp::UnitPixel); }
static gp::RectF measure(CGContextRef c, const std::wstring& t, gp::Font* f) { gp::RectF r; c->draw().MeasureString(t.c_str(), INT(t.size()), f, gp::PointF(0, 0), gp::StringFormat::GenericTypographic(), &r); return r; }
void draw_text(CGContextRef c, const id& text, double x, double y, double size, bool bold, double white) {
    std::unique_ptr<gp::Font> f(mono(c, size, bold)); const std::wstring t = wide(text->str); gp::SolidBrush b(CGContext::color(white, white, white, 1)); const auto r = measure(c, t, f.get());
    c->draw().DrawString(t.c_str(), INT(t.size()), f.get(), gp::PointF(float(x), c->flip(y) - r.Height), gp::StringFormat::GenericTypographic(), &b);
}
void draw_text_box(CGContextRef c, const id& text, CGRect r, double size, double white) {
    std::unique_ptr<gp::Font> f(mono(c, size, false)); const std::wstring t = wide(text->str); gp::SolidBrush b(CGContext::color(white, white, white, 1));
    c->draw().DrawString(t.c_str(), INT(t.size()), f.get(), gp::RectF(float(r.origin.x), c->flip(r.origin.y + r.size.height), float(r.size.width), float(r.size.height)), gp::StringFormat::GenericTypographic(), &b);
}
void draw_pill(CGContextRef c, const id& text, double x, double y) {
    std::unique_ptr<gp::Font> f(mono(c, 13, true)); const auto r = measure(c, wide(text->str), f.get());
    const float w = r.Width + 18, h = r.Height + 8, left = float(x), top = c->flip(y) - h, d = 12; gp::GraphicsPath p;
    p.AddArc(left, top, d, d, 180, 90); p.AddArc(left + w - d, top, d, d, 270, 90); p.AddArc(left + w - d, top + h - d, d, d, 0, 90); p.AddArc(left, top + h - d, d, d, 90, 90); p.CloseFigure();
    gp::SolidBrush b(CGContext::color(.06, .06, .06, .78)); gp::Pen pen(CGContext::color(1, 1, 1, .18), 1); c->draw().FillPath(&b, &p); c->draw().DrawPath(&pen, &p);
    draw_text(c, text, x + 9, y + 4, 13, true, .96);
}

// One block of fixed Huffman codes with the most recent match for each three bytes: enough for selection masks.
std::string zlib_deflate(const uint8_t* p, size_t n) {
    std::string out("\x78\x9c", 2); uint64_t bits = 0; int have = 0;
    auto put = [&](uint32_t v, int k) { bits |= uint64_t(v) << have; have += k; while (have >= 8) { out += char(bits); bits >>= 8; have -= 8; } };
    auto code = [&](uint32_t v, int k) { uint32_t r = 0; for (int i = 0; i < k; ++i) r |= (v >> i & 1) << (k - 1 - i); put(r, k); };
    auto symbol = [&](int s) { if (s < 144) code(0x30 + s, 8); else if (s < 256) code(0x190 + s - 144, 9); else if (s < 280) code(s - 256, 7); else code(0xc0 + s - 280, 8); };
    static const int lengthBase[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258}, lengthExtra[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const int farBase[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    std::vector<int64_t> last(1 << 15, -1 << 20); auto hash = [&](size_t i) { return ((p[i] | p[i + 1] << 8 | p[i + 2] << 16) * 2654435761u) >> 17; };
    put(1, 1); put(1, 2);
    for (size_t i = 0; i < n;) {
        size_t len = 0; int64_t from = -1;
        if (i + 3 <= n) { auto& slot = last[hash(i)]; if (int64_t(i) - slot <= 32768) { from = slot; while (len < 258 && i + len < n && p[size_t(from) + len] == p[i + len]) ++len; } slot = int64_t(i); }
        if (len < 3) { symbol(p[i++]); continue; }
        int k = 28; while (lengthBase[k] > int(len)) --k;
        symbol(257 + k); put(uint32_t(len) - lengthBase[k], lengthExtra[k]);
        const int dist = int(int64_t(i) - from); int d = 29; while (farBase[d] > dist) --d;
        code(d, 5); put(dist - farBase[d], d < 4 ? 0 : d / 2 - 1);
        for (size_t e = i + len; ++i < e;) if (i + 3 <= n) last[hash(i)] = int64_t(i);
    }
    symbol(256); if (have) put(0, 8 - have);
    uint32_t a = 1, b = 0; for (size_t i = 0; i < n; ++i) { a = (a + p[i]) % 65521; b = (b + a) % 65521; }
    for (uint32_t v : {b >> 8, b, a >> 8, a}) out += char(v);
    return out;
}
