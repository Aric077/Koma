#include "graphics.hpp"
#undef self
#undef __attribute__
#include "../../platform/common/koma_color_space.hpp"
#include "resample.hpp"
#include <d2d1.h>
#include <dwrite_3.h>
#include <wrl/client.h>
#include <optional>
#pragma comment(lib, "dwrite.lib")
using Microsoft::WRL::ComPtr;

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

// ---- Shapes: polygons in pixels, y down, filled with exact area coverage ------------------------
namespace {
struct Edge { double x0, y0, x1, y1; };
struct Shape {
    std::vector<Edge> edges; double left = 1e30, top = 1e30, right = -1e30, bottom = -1e30;
    void add(const std::vector<CGPoint>& p) {
        for (size_t i = 0; i < p.size(); ++i) {
            const CGPoint a = p[i], b = p[(i + 1) % p.size()]; edges.push_back({a.x, a.y, b.x, b.y});
            left = std::min(left, a.x); right = std::max(right, a.x); top = std::min(top, a.y); bottom = std::max(bottom, a.y);
        }
    }
    // Adds a convex piece of a stroke. All pieces turn the same way so that overlaps never cancel.
    void piece(std::vector<CGPoint> p) {
        double area = 0; for (size_t i = 0; i < p.size(); ++i) { const CGPoint a = p[i], b = p[(i + 1) % p.size()]; area += a.x * b.y - b.x * a.y; }
        if (area < 0) std::reverse(p.begin(), p.end());
        add(p);
    }
    // Coverage of the pixels [x0, x0 + n) of row y. acc holds n + 2 zeros and is cleared again.
    void row(int y, int x0, int n, float* acc, float* out) const {
        for (const Edge& e : edges) {
            const bool down = e.y1 > e.y0; const double ya = down ? e.y0 : e.y1, yb = down ? e.y1 : e.y0;
            if (yb <= y || ya >= y + 1 || ya == yb) continue;
            const double slope = (e.x1 - e.x0) / (e.y1 - e.y0), a = std::max<double>(ya, y), b = std::min<double>(yb, y + 1);
            double xa = std::clamp(e.x0 + (a - e.y0) * slope - x0, 0., double(n)), xb = std::clamp(e.x0 + (b - e.y0) * slope - x0, 0., double(n));
            const double d = (b - a) * (down ? 1 : -1); if (xa > xb) std::swap(xa, xb);
            const int first = int(xa), last = int(std::ceil(xb));
            if (last <= first + 1) { const double m = (xa + xb) / 2 - first; acc[first] += float(d * (1 - m)); acc[first + 1] += float(d * m); continue; }
            const double s = d / (xb - xa); double before = 0;                    // area left of each pixel's right side, summed
            for (int i = first; i < last; ++i) {
                const double l = std::max<double>(xa, i), r = std::min<double>(xb, i + 1), covered = s * ((r - l) * (i + 1 - (l + r) / 2) + (l - xa));
                acc[i] += float(covered - before); before = covered;
            }
            acc[last] += float(d - before);
        }
        float sum = 0; for (int i = 0; i < n; ++i) { sum += acc[i]; out[i] = std::min(std::fabs(sum), 1.f); }
        std::fill(acc, acc + n + 2, 0.f);
    }
};

struct Matrix { double a = 1, b = 0, c = 0, d = 1, x = 0, y = 0; CGPoint at(CGPoint p) const { return {a * p.x + c * p.y + x, b * p.x + d * p.y + y}; } };
using Outline = CGPathData;
Outline rounded(CGRect r, double radius) {
    const double x = r.origin.x, y = r.origin.y, w = r.size.width, h = r.size.height; Outline o;
    if (radius <= 0) { o.lines.push_back({{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}); o.closed.push_back(true); return o; }
    const int n = std::max(3, int(std::ceil(1.6 / std::sqrt(.08 / radius)))); std::vector<CGPoint> p; const double pi = 3.14159265358979323846;
    const CGPoint c[4] = {{x + w - radius, y + radius}, {x + w - radius, y + h - radius}, {x + radius, y + h - radius}, {x + radius, y + radius}};
    for (int k = 0; k < 4; ++k) for (int i = 0; i <= n; ++i) { const double t = pi / 2 * (k - 1 + double(i) / n); p.push_back({c[k].x + radius * cos(t), c[k].y + radius * sin(t)}); }
    o.lines.push_back(std::move(p)); o.closed.push_back(true); return o;
}
}

struct ShadowStyle { CGSize offset; double blur = 0; CGColorValue color; bool on = false; };
struct State { CGColorValue fill, stroke; double line = 1; Matrix m; std::vector<std::shared_ptr<Shape>> clips; ShadowStyle shadow; bool screen = false; };
struct CGContext {
    size_t w, h; int bits; ColorName space; std::shared_ptr<void> own; void* px = nullptr;
    State s; std::vector<State> saved; Outline path;
};

static koma::ColorSpace named(ColorName n) { static const koma::ColorSpace all[] = {koma::ColorSpace::SRGB, koma::ColorSpace::DisplayP3, koma::ColorSpace::AdobeRGB, koma::ColorSpace::ProPhotoRGB}; return all[n]; }
static koma::Vec3 ink(const CGColorValue& c, ColorName space) {
    if (space == kCGColorSpaceSRGB) return {float(c.r), float(c.g), float(c.b)};
    const auto to = named(space);
    return koma::oetf(to, koma::clamp_vec3(koma::rgb_to_rgb_matrix(koma::ColorSpace::SRGB, to).mul(koma::eotf(koma::ColorSpace::SRGB, {float(c.r), float(c.g), float(c.b)})), 0, 1));
}
template<class F> static void rows(int y0, int y1, size_t width, F f) {
    if (size_t(y1 - y0) * width > 300000) parallel_rows(size_t(y1 - y0), [&](size_t i) { f(y0 + int(i)); }); else for (int y = y0; y < y1; ++y) f(y);
}
template<class T, class Color> static void blend_row(T* d, float top, const float* cov, int x0, int y, int n, bool screen, const Color& color) {
    for (int i = 0; i < n; ++i, d += 4) {
        if (cov[i] <= 0) continue;
        float rgba[4]; color(y, x0 + i, rgba); const float a = cov[i] * rgba[3];
        for (int k = 0; k < 3; ++k) { const float was = d[k], s = rgba[k] * top; d[k] = T(std::clamp(was + a * (screen ? s - s * was / top : s - was), 0.f, top) + .5f); }
    }
}
// cover(y, x0, n, out) gives the coverage of a row, color(y, x, rgba) its colour in the space of the canvas.
template<class Cover, class Color> static void composite(CGContext* c, double left, double top, double right, double bottom, Cover cover, Color color) {
    const int x0 = std::max(0, int(std::floor(left))), y0 = std::max(0, int(std::floor(top))), x1 = std::min(int(c->w), int(std::ceil(right))), y1 = std::min(int(c->h), int(std::ceil(bottom)));
    if (x0 >= x1 || y0 >= y1) return;
    const int n = x1 - x0; const bool screen = c->s.screen;
    rows(y0, y1, size_t(n), [&](int y) {
        thread_local std::vector<float> cov, clip, acc; cov.resize(n); clip.resize(n); if (acc.size() < size_t(n) + 2) acc.assign(size_t(n) + 2, 0.f);
        cover(y, x0, n, acc.data(), cov.data());
        for (auto& s : c->s.clips) { s->row(y, x0, n, acc.data(), clip.data()); for (int i = 0; i < n; ++i) cov[i] *= clip[i]; }
        const size_t at = (size_t(y) * c->w + size_t(x0)) * 4;
        if (c->bits == 16) blend_row(static_cast<uint16_t*>(c->px) + at, 65535.f, cov.data(), x0, y, n, screen, color); else blend_row(static_cast<uint8_t*>(c->px) + at, 255.f, cov.data(), x0, y, n, screen, color);
    });
}
static auto solid(const koma::Vec3& v, double alpha) { return [v, a = float(alpha)](int, int, float* o) { o[0] = v.x; o[1] = v.y; o[2] = v.z; o[3] = a; }; }

// The blurred shape is made at a reduced size, where the blur is still at least six pixels wide.
static void cast_shadow(CGContext* c, const Shape& s, double alpha) {
    const ShadowStyle& sh = c->s.shadow; const double sigma = sh.blur / 2, k = std::max(1., std::floor(sigma / 6)), fine = sigma / k; const int pad = int(std::ceil(fine * 3)) + 2;
    const double left = std::floor(s.left / k) - pad, top = std::floor(s.top / k) - pad; const int w = int(std::ceil(s.right / k) - left) + pad, h = int(std::ceil(s.bottom / k) - top) + pad;
    Shape t; for (const Edge& e : s.edges) t.edges.push_back({e.x0 / k, e.y0 / k, e.x1 / k, e.y1 / k});
    std::vector<float> a(size_t(w) * h), b(a.size()), g(size_t(pad) * 2 + 1); float sum = 0;
    for (int i = -pad; i <= pad; ++i) sum += g[size_t(i + pad)] = fine > .01 ? float(std::exp(-i * i / (2 * fine * fine))) : float(i == 0);
    for (float& v : g) v /= sum;
    rows(0, h, size_t(w) * 8, [&](int y) {
        std::vector<float> acc(size_t(w) + 2), line(w); t.row(y + int(top), int(left), w, acc.data(), line.data()); float* o = &b[size_t(y) * w];
        for (int x = 0; x < w; ++x) if (line[x] > 0) for (int i = std::max(-pad, -x); i <= std::min(pad, w - 1 - x); ++i) o[x + i] += line[x] * g[size_t(i + pad)];
    });
    rows(0, h, size_t(w) * 8, [&](int y) {
        float* o = &a[size_t(y) * w];
        for (int i = std::max(-pad, -y); i <= std::min(pad, h - 1 - y); ++i) { const float* p = &b[size_t(y + i) * w]; const float f = g[size_t(i + pad)]; for (int x = 0; x < w; ++x) o[x] += p[x] * f; }
    });
    const double dx = sh.offset.width, dy = -sh.offset.height;
    composite(c, left * k + dx, top * k + dy, (left + w) * k + dx, (top + h) * k + dy, [&](int y, int x0, int n, float*, float* out) {
        const double v = std::clamp((y + .5 - dy) / k - top - .5, 0., h - 1.001); const int j = int(v); const float fy = float(v - j); const float *p = &a[size_t(j) * w], *q = p + w;
        for (int i = 0; i < n; ++i) { const double u = std::clamp((x0 + i + .5 - dx) / k - left - .5, 0., w - 1.001); const int m = int(u); const float fx = float(u - m);
            out[i] = (p[m] * (1 - fx) + p[m + 1] * fx) * (1 - fy) + (q[m] * (1 - fx) + q[m + 1] * fx) * fy; }
    }, solid(ink(sh.color, c->space), sh.color.a * alpha));
}
static void paint(CGContext* c, const Shape& s, const CGColorValue& color) {
    if (s.edges.empty() || color.a <= 0) return;
    if (c->s.shadow.on) cast_shadow(c, s, color.a);
    composite(c, s.left, s.top, s.right, s.bottom, [&](int y, int x0, int n, float* acc, float* out) { s.row(y, x0, n, acc, out); }, solid(ink(color, c->space), color.a));
}
static CGPoint device(CGContext* c, CGPoint p) { p = c->s.m.at(p); return {p.x, double(c->h) - p.y}; }
static Shape filled(CGContext* c, const Outline& o, bool transform) {
    Shape s; for (auto& l : o.lines) { std::vector<CGPoint> p; for (auto& q : l) p.push_back(transform ? device(c, q) : CGPoint{q.x, double(c->h) - q.y}); s.add(p); } return s;
}
static Shape stroked(CGContext* c, const Outline& o) {
    Shape s; const double half = c->s.line * std::sqrt(std::fabs(c->s.m.a * c->s.m.d - c->s.m.b * c->s.m.c)) / 2;
    for (size_t k = 0; k < o.lines.size(); ++k) {
        std::vector<CGPoint> p; for (auto& q : o.lines[k]) { const CGPoint d{q.x, double(c->h) - q.y}; if (p.empty() || std::hypot(d.x - p.back().x, d.y - p.back().y) > 1e-6) p.push_back(d); }
        if (o.closed[k] && p.size() > 2 && std::hypot(p[0].x - p.back().x, p[0].y - p.back().y) < 1e-6) p.pop_back();
        const size_t n = p.size(), count = o.closed[k] ? n : n - 1; if (n < 2) continue;
        auto normal = [&](size_t i) { const CGPoint a = p[i % n], b = p[(i + 1) % n]; const double l = std::hypot(b.x - a.x, b.y - a.y); return CGPoint{-(b.y - a.y) / l * half, (b.x - a.x) / l * half}; };
        for (size_t i = 0; i < count; ++i) {
            const CGPoint a = p[i], b = p[(i + 1) % n], v = normal(i); s.piece({{a.x + v.x, a.y + v.y}, {b.x + v.x, b.y + v.y}, {b.x - v.x, b.y - v.y}, {a.x - v.x, a.y - v.y}});
            if (i + 1 == count && !o.closed[k]) break;
            CGPoint u = normal(i + 1); const double turn = v.x * u.y - v.y * u.x, cosine = (v.x * u.x + v.y * u.y) / (half * half); if (std::fabs(turn) < 1e-12) continue;
            CGPoint e = v; if (turn > 0) { e = {-v.x, -v.y}; u = {-u.x, -u.y}; }      // the outer side of the bend
            std::vector<CGPoint> join{b, {b.x + e.x, b.y + e.y}};
            if (cosine > -.98) join.push_back({b.x + (e.x + u.x) / (1 + cosine), b.y + (e.y + u.y) / (1 + cosine)});
            join.push_back({b.x + u.x, b.y + u.y}); s.piece(join);
        }
    }
    return s;
}

// ---- The CoreGraphics calls ---------------------------------------------------------------------
CGContextRef CGBitmapContextCreate(void* data, size_t w, size_t h, int bits, size_t, CGColorSpaceRef space, int) {
    if (!w || !h || (bits != 8 && bits != 16)) return nullptr;
    auto* c = new CGContext{w, h, bits, *space};
    if (!data) { data = calloc(w * h, size_t(bits) / 2); if (!data) { delete c; return nullptr; } c->own = std::shared_ptr<void>(data, free); }
    c->px = data; return c;
}
CGContextRef cf_create_canvas_context(size_t w, size_t h, bool bits16, CGImageRef photo, CGColorSpaceRef* space) {
    CGColorSpaceRef s = photo ? &photo->space : CGColorSpaceCreateWithName(kCGColorSpaceSRGB); CGContextRef c = CGBitmapContextCreate(nullptr, w, h, bits16 ? 16 : 8, 0, s, 0);
    if (c && space) *space = CGColorSpaceCreateWithName(*s);
    return c;
}
void CGContextRelease(CGContextRef c) { delete c; }
// The image takes over the pixels of the canvas; drawing ends here.
CGImageRef CGBitmapContextCreateImage(CGContextRef c) {
    std::shared_ptr<void> p = c->own; const size_t bytes = c->w * c->h * size_t(c->bits) / 2;
    if (!p) { void* copy = malloc(bytes); if (!copy) return nullptr; memcpy(copy, c->px, bytes); p = std::shared_ptr<void>(copy, free); }
    if (c->bits == 8) { auto* q = static_cast<uint8_t*>(p.get()); for (size_t i = 3; i < bytes; i += 4) q[i] = 255; }
    else { auto* q = static_cast<uint16_t*>(p.get()); for (size_t i = 3; i < bytes / 2; i += 4) q[i] = 65535; }
    return new CGImage{c->w, c->h, c->bits, c->space, p};
}
void CGContextSaveGState(CGContextRef c) { c->saved.push_back(c->s); }
void CGContextRestoreGState(CGContextRef c) { if (!c->saved.empty()) { c->s = std::move(c->saved.back()); c->saved.pop_back(); } }
void CGContextTranslateCTM(CGContextRef c, double x, double y) { const CGPoint p = c->s.m.at({x, y}); c->s.m.x = p.x; c->s.m.y = p.y; }
void CGContextScaleCTM(CGContextRef c, double x, double y) { Matrix& m = c->s.m; m.a *= x; m.b *= x; m.c *= y; m.d *= y; }
void CGContextRotateCTM(CGContextRef c, double t) { const Matrix m = c->s.m; const double s = sin(t), k = cos(t); c->s.m = {m.a * k + m.c * s, m.b * k + m.d * s, m.c * k - m.a * s, m.d * k - m.b * s, m.x, m.y}; }
void CGContextSetBlendMode(CGContextRef c, CGBlendMode mode) { c->s.screen = mode == kCGBlendModeScreen; }
void CGContextSetShadowWithColor(CGContextRef c, CGSize offset, double blur, CGColorRef color) { c->s.shadow = {offset, blur, color ? *color : CGColorValue{}, color != nullptr}; }
void CGContextSetFillColorWithColor(CGContextRef c, CGColorRef v) { c->s.fill = *v; }
void CGContextSetFillColorWithColor(CGContextRef c, const id& v) { v->getRed_green_blue_alpha(&c->s.fill.r, &c->s.fill.g, &c->s.fill.b, &c->s.fill.a); }
void CGContextSetRGBFillColor(CGContextRef c, double r, double g, double b, double a) { c->s.fill = {r, g, b, a}; }
void CGContextSetRGBStrokeColor(CGContextRef c, double r, double g, double b, double a) { c->s.stroke = {r, g, b, a}; }
void CGContextSetLineWidth(CGContextRef c, double w) { c->s.line = w; }
void CGContextBeginPath(CGContextRef c) { c->path = {}; }
void CGContextMoveToPoint(CGContextRef c, double x, double y) { c->path.lines.push_back({c->s.m.at({x, y})}); c->path.closed.push_back(false); }
void CGContextAddLineToPoint(CGContextRef c, double x, double y) { if (!c->path.lines.empty()) c->path.lines.back().push_back(c->s.m.at({x, y})); }
void CGContextAddArc(CGContextRef c, double x, double y, double r, double a, double b, int clockwise) {
    const double pi = 3.14159265358979323846; if (clockwise) while (b > a) b -= 2 * pi; else while (b < a) b += 2 * pi;
    for (int i = 0; i <= 32; ++i) { const double t = a + (b - a) * i / 32; CGContextAddLineToPoint(c, x + r * cos(t), y + r * sin(t)); }
}
void CGContextClosePath(CGContextRef c) { if (!c->path.closed.empty()) c->path.closed.back() = true; }
void CGContextAddPath(CGContextRef c, CGPathRef p) { for (size_t k = 0; k < p->lines.size(); ++k) { c->path.lines.emplace_back(); for (auto& q : p->lines[k]) c->path.lines.back().push_back(c->s.m.at(q)); c->path.closed.push_back(p->closed[k]); } }
void CGContextFillPath(CGContextRef c) { paint(c, filled(c, c->path, false), c->s.fill); c->path = {}; }
void CGContextStrokePath(CGContextRef c) { paint(c, stroked(c, c->path), c->s.stroke); c->path = {}; }
void CGContextClip(CGContextRef c) { c->s.clips.push_back(std::make_shared<Shape>(filled(c, c->path, false))); c->path = {}; }
void CGContextFillRect(CGContextRef c, CGRect r) { paint(c, filled(c, rounded(r, 0), true), c->s.fill); }
void CGContextFillEllipseInRect(CGContextRef c, CGRect r) { CGPathData p; CGPathAddEllipseInRect(&p, nullptr, r); paint(c, filled(c, p, true), c->s.fill); }
void CGContextStrokeRect(CGContextRef c, CGRect r) { const Outline kept = std::exchange(c->path, {}); CGPathData p = rounded(r, 0); CGContextAddPath(c, &p); CGContextStrokePath(c); c->path = kept; }

CGPathRef CGPathCreateWithRoundedRect(CGRect r, double radius, double, std::nullptr_t) { return new CGPathData(rounded(r, std::min(radius, std::min(r.size.width, r.size.height) / 2))); }
void CGPathMoveToPoint(CGMutablePathRef p, std::nullptr_t, double x, double y) { p->lines.push_back({{x, y}}); p->closed.push_back(false); }
void CGPathAddLineToPoint(CGMutablePathRef p, std::nullptr_t, double x, double y) { p->lines.back().push_back({x, y}); }
void CGPathCloseSubpath(CGMutablePathRef p) { p->closed.back() = true; }
void CGPathAddEllipseInRect(CGMutablePathRef p, std::nullptr_t, CGRect r) {
    std::vector<CGPoint> l; const double a = r.size.width / 2, b = r.size.height / 2; const int n = std::max(12, int(std::ceil(6.4 / std::sqrt(.08 / std::max(1., std::max(a, b))))));
    for (int i = 0; i < n; ++i) { const double t = 6.283185307179586 * i / n; l.push_back({r.origin.x + a + a * cos(t), r.origin.y + b + b * sin(t)}); }
    p->lines.push_back(std::move(l)); p->closed.push_back(true);
}

void CGContextDrawLinearGradient(CGContextRef c, CGGradientRef g, CGPoint from, CGPoint to, int) {
    const CGPoint a = device(c, from), b = device(c, to); const double dx = b.x - a.x, dy = b.y - a.y, len = dx * dx + dy * dy; if (len <= 0) return;
    // Colours are mixed as given and then converted. Nothing is drawn beyond the two ends.
    std::vector<std::array<float, 4>> table(1025);
    for (size_t i = 0; i < table.size(); ++i) { const double t = double(i) / 1024; const CGColorValue &p = g->from, &q = g->to; const CGColorValue v{p.r + (q.r - p.r) * t, p.g + (q.g - p.g) * t, p.b + (q.b - p.b) * t, p.a + (q.a - p.a) * t}; const auto k = ink(v, g->space == kCGColorSpaceSRGB ? c->space : kCGColorSpaceSRGB); table[i] = {k.x, k.y, k.z, float(v.a)}; }
    composite(c, 0, 0, double(c->w), double(c->h), [](int, int, int n, float*, float* out) { std::fill(out, out + n, 1.f); },
        [&](int y, int x, float* o) { const double t = ((x + .5 - a.x) * dx + (y + .5 - a.y) * dy) / len; if (t < 0 || t > 1) { o[0] = o[1] = o[2] = o[3] = 0; return; } memcpy(o, table[size_t(t * 1024 + .5)].data(), 16); });
}
CGGradientRef CGGradientCreateWithColorComponents(CGColorSpaceRef space, const double* v, const double*, size_t) { return new CGGradientData{*space, {v[0], v[1], v[2], v[3]}, {v[4], v[5], v[6], v[7]}}; }

// A photo at its own size keeps its exact values, inside the clip.
void CGContextDrawImage(CGContextRef c, CGRect r, CGImageRef image) {
    const CGPoint at = device(c, {r.origin.x, r.origin.y + r.size.height}); const long w = std::lround(r.size.width), h = std::lround(r.size.height), x0 = std::lround(at.x), y0 = std::lround(at.y); if (w < 1 || h < 1) return;
    CGImageRef m = size_t(w) == image->w && size_t(h) == image->h && image->space == c->space ? CGImageRetain(image) : convert_image(image, size_t(w), size_t(h), c->space); if (!m) return;
    const int y1 = int(std::min<long>(long(c->h), y0 + h)), left = int(std::max(0l, x0)), right = int(std::min<long>(long(c->w), x0 + w)); const int n = right - left;
    if (n > 0 && y1 > std::max(0l, y0)) rows(int(std::max(0l, y0)), y1, size_t(n), [&](int y) {
        std::vector<float> cov, clip, acc; bool whole = true;
        if (!c->s.clips.empty()) { cov.assign(n, 1.f); clip.resize(n); acc.assign(size_t(n) + 2, 0.f); for (auto& s : c->s.clips) { s->row(y, left, n, acc.data(), clip.data()); for (int i = 0; i < n; ++i) { cov[i] *= clip[i]; } } for (float v : cov) if (v < .99999f) { whole = false; break; } }
        const size_t to = (size_t(y) * c->w + size_t(left)) * 4, from = (size_t(y - y0) * m->w + size_t(left - x0)) * 4;
        auto copy = [&](auto* d, const auto* s, auto value) { for (int i = 0; i < n; ++i, d += 4, s += 4) { if (whole || cov[i] >= .99999f) for (int k = 0; k < 3; ++k) d[k] = value(s[k]); else if (cov[i] > 0) for (int k = 0; k < 3; ++k) d[k] = std::remove_reference_t<decltype(*d)>(d[k] + (float(value(s[k])) - d[k]) * cov[i] + .5f); } };
        if (c->bits == 16) { auto* d = static_cast<uint16_t*>(c->px) + to; if (m->bits == 16) copy(d, static_cast<const uint16_t*>(m->pixels.get()) + from, [](uint16_t v) { return v; }); else copy(d, static_cast<const uint8_t*>(m->pixels.get()) + from, [](uint8_t v) { return uint16_t(v * 257); }); }
        else { auto* d = static_cast<uint8_t*>(c->px) + to; if (m->bits == 16) copy(d, static_cast<const uint16_t*>(m->pixels.get()) + from, [](uint16_t v) { return uint8_t((v + 128) / 257); }); else copy(d, static_cast<const uint8_t*>(m->pixels.get()) + from, [](uint8_t v) { return v; }); }
    });
    CGImageRelease(m);
}
CGImageRef CGImageCreateWithImageInRect(CGImageRef m, CGRect r) {
    const size_t x0 = size_t(std::clamp(r.origin.x, 0., double(m->w))), y0 = size_t(std::clamp(r.origin.y, 0., double(m->h)));
    const size_t w = std::min(size_t(r.size.width), m->w - x0), h = std::min(size_t(r.size.height), m->h - y0), step = size_t(m->bits / 2);
    if (!w || !h) return nullptr;
    auto* out = static_cast<uint8_t*>(malloc(w * h * step)); if (!out) return nullptr;
    for (size_t y = 0; y < h; ++y) memcpy(out + y * w * step, static_cast<const uint8_t*>(m->pixels.get()) + ((y + y0) * m->w + x0) * step, w * step);
    return new CGImage{w, h, m->bits, m->space, std::shared_ptr<void>(out, free)};
}

// CFMount.mm's backdrop: the photo fills the canvas, blurred in linear light at 900 pixels or less, edges repeated.
void backdrop(CGContextRef ctx, CGImageRef image, CGRect canvas, double radius, CGColorSpaceRef, bool) {
    const double w = canvas.size.width, h = canvas.size.height, scale = std::min(1., 900. / std::max(w, h)), zoom = std::max(w / image->w, h / image->h) * scale, sigma = radius * scale;
    const int tw = std::max(1, int(std::ceil(image->w * zoom))), th = std::max(1, int(std::ceil(image->h * zoom))); const auto space = named(image->space);
    std::vector<float> light(image->bits == 16 ? 65536 : 256); for (size_t i = 0; i < light.size(); ++i) { const float v = float(i) / float(light.size() - 1); light[i] = koma::eotf(space, {v, v, v}).x; }
    using Pixel = std::array<float, 3>; std::vector<Pixel> a(size_t(tw) * th), b(a.size());
    rows(0, th, image->w * 8, [&](int y) {
        const size_t y0 = std::min(image->h - 1, size_t(y / zoom)), y1 = std::clamp(size_t((y + 1) / zoom), y0 + 1, image->h);
        for (int x = 0; x < tw; ++x) {
            const size_t x0 = std::min(image->w - 1, size_t(x / zoom)), x1 = std::clamp(size_t((x + 1) / zoom), x0 + 1, image->w); double sum[3]{};
            for (size_t j = y0; j < y1; ++j) for (size_t i = x0; i < x1; ++i) for (int k = 0; k < 3; ++k) { const size_t at = (j * image->w + i) * 4 + size_t(k); sum[k] += light[image->bits == 16 ? static_cast<const uint16_t*>(image->pixels.get())[at] : static_cast<const uint8_t*>(image->pixels.get())[at]]; }
            for (int k = 0; k < 3; ++k) a[size_t(y) * tw + x][k] = float(sum[k] / double((y1 - y0) * (x1 - x0)));
        }
    });
    const int reach = int(std::ceil(sigma * 3)); std::vector<float> g; float total = 0; for (int i = -reach; i <= reach; ++i) { g.push_back(float(std::exp(-i * i / (2 * sigma * sigma)))); total += g.back(); } for (float& v : g) v /= total;
    auto blur = [&](const std::vector<Pixel>& from, std::vector<Pixel>& to, bool across) { rows(0, th, size_t(tw) * 64, [&](int y) { for (int x = 0; x < tw; ++x) { Pixel s{}; for (int i = -reach; i <= reach; ++i) { const Pixel& p = across ? from[size_t(y) * tw + std::clamp(x + i, 0, tw - 1)] : from[size_t(std::clamp(y + i, 0, th - 1)) * tw + x]; for (int k = 0; k < 3; ++k) s[k] += p[k] * g[size_t(i + reach)]; } to[size_t(y) * tw + x] = s; } }); };
    blur(a, b, true); blur(b, a, false);
    for (Pixel& p : a) { const auto v = koma::oetf(space, koma::clamp_vec3({p[0], p[1], p[2]}, 0, 1)); p = {v.x, v.y, v.z}; }
    const double left = (image->w * zoom - w * scale) / 2, top = (image->h * zoom - h * scale) / 2;
    auto weights = [](double t, float* k) { k[0] = float(((-.5 * t + 1) * t - .5) * t); k[1] = float((1.5 * t - 2.5) * t * t + 1); k[2] = float(((-1.5 * t + 2) * t + .5) * t); k[3] = float((.5 * t - .5) * t * t); };
    rows(0, int(ctx->h), ctx->w, [&](int y) {
        std::vector<Pixel> line(size_t(tw) + 3); float k[4]; const double v = (y + .5) * scale + top - .5; const int j = int(std::floor(v)); weights(v - j, k);
        for (int x = 0; x < tw + 3; ++x) { Pixel s{}; for (int i = 0; i < 4; ++i) { const Pixel& p = a[size_t(std::clamp(j - 1 + i, 0, th - 1)) * tw + std::clamp(x - 1, 0, tw - 1)]; for (int q = 0; q < 3; ++q) s[q] += p[q] * k[i]; } line[size_t(x)] = s; }
        for (size_t x = 0; x < ctx->w; ++x) {
            const double u = std::clamp((x + .5) * scale + left - .5, 0., tw - 1.); const int m = int(u); weights(u - m, k); const size_t at = (size_t(y) * ctx->w + x) * 4;
            for (int q = 0; q < 3; ++q) { float s = 0; for (int i = 0; i < 4; ++i) s += line[size_t(m + i)][q] * k[i]; s = std::clamp(s, 0.f, 1.f); if (ctx->bits == 16) static_cast<uint16_t*>(ctx->px)[at + q] = uint16_t(s * 65535 + .5f); else static_cast<uint8_t*>(ctx->px)[at + q] = uint8_t(s * 255 + .5f); }
        }
    });
    CGContextSetRGBFillColor(ctx, .025, .03, .05, .19); CGContextFillRect(ctx, canvas);
}

// ---- Text: DirectWrite lays it out and gives the outlines, the canvas fills them ----------------
const id NSFontAttributeName = S("font"), NSForegroundColorAttributeName = S("ink"), NSKernAttributeName = S("kern"), NSShadowAttributeName = S("shadow");
namespace {
// The Mac's own faces are not on Windows. `scale` brings the substitute to the size of the original,
// and the line metrics are those of the original so that text keeps its place in the layout.
struct Face { const wchar_t* family; double scale, ascent, descent; };
Face face_named(const std::string& n) {
    if (n == "mono") return {L"Consolas", 1.09, .952, .241};
    if (n.starts_with("Georgia")) return {L"Georgia", 1, .917, .219};
    if (n == "SnellRoundhand") return {L"Segoe Script", .82, .95, .33};
    return {L"Segoe UI", 1, .952, .241};
}
struct Sink : ID2D1SimplifiedGeometrySink {
    std::vector<std::vector<CGPoint>>& out; double x, y;
    Sink(std::vector<std::vector<CGPoint>>& o, double x, double y) : out(o), x(x), y(y) {}
    void add(D2D1_POINT_2F p) { out.back().push_back({p.x + x, p.y + y}); }
    HRESULT __stdcall QueryInterface(REFIID, void** v) override { *v = nullptr; return E_NOINTERFACE; } ULONG __stdcall AddRef() override { return 1; } ULONG __stdcall Release() override { return 1; }
    void __stdcall SetFillMode(D2D1_FILL_MODE) override {} void __stdcall SetSegmentFlags(D2D1_PATH_SEGMENT) override {}
    void __stdcall BeginFigure(D2D1_POINT_2F p, D2D1_FIGURE_BEGIN) override { out.emplace_back(); add(p); }
    void __stdcall AddLines(const D2D1_POINT_2F* p, UINT32 n) override { for (UINT32 i = 0; i < n; ++i) add(p[i]); }
    void __stdcall AddBeziers(const D2D1_BEZIER_SEGMENT* b, UINT32 n) override {
        for (UINT32 k = 0; k < n; ++k) { const CGPoint a = out.back().back(); const double ax = a.x - x, ay = a.y - y, reach = std::hypot(b[k].point3.x - ax, b[k].point3.y - ay); const int steps = std::clamp(int(std::sqrt(reach) * 2) + 2, 3, 24);
            for (int i = 1; i <= steps; ++i) { const double t = double(i) / steps, u = 1 - t, c0 = u * u * u, c1 = 3 * u * u * t, c2 = 3 * u * t * t, c3 = t * t * t;
                out.back().push_back({x + c0 * ax + c1 * b[k].point1.x + c2 * b[k].point2.x + c3 * b[k].point3.x, y + c0 * ay + c1 * b[k].point1.y + c2 * b[k].point2.y + c3 * b[k].point3.y}); } }
    }
    void __stdcall EndFigure(D2D1_FIGURE_END) override {} HRESULT __stdcall Close() override { return S_OK; }
};
struct Outliner : IDWriteTextRenderer {
    std::vector<std::vector<CGPoint>> out;
    HRESULT __stdcall QueryInterface(REFIID, void** v) override { *v = nullptr; return E_NOINTERFACE; } ULONG __stdcall AddRef() override { return 1; } ULONG __stdcall Release() override { return 1; }
    HRESULT __stdcall IsPixelSnappingDisabled(void*, BOOL* v) override { *v = TRUE; return S_OK; }
    HRESULT __stdcall GetCurrentTransform(void*, DWRITE_MATRIX* m) override { *m = {1, 0, 0, 1, 0, 0}; return S_OK; } HRESULT __stdcall GetPixelsPerDip(void*, FLOAT* v) override { *v = 1; return S_OK; }
    HRESULT __stdcall DrawGlyphRun(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE, const DWRITE_GLYPH_RUN* r, const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override { Sink s(out, x, y); return r->fontFace->GetGlyphRunOutline(r->fontEmSize, r->glyphIndices, r->glyphAdvances, r->glyphOffsets, r->glyphCount, r->isSideways, r->bidiLevel & 1, &s); }
    HRESULT __stdcall DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return S_OK; } HRESULT __stdcall DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
    HRESULT __stdcall DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override { return S_OK; }
};
struct Line { std::vector<std::vector<CGPoint>> outline; double width = 0, ascent = 0, descent = 0; };       // y down, the first baseline at 0
Line lay_out(const id& text, const std::string& face, double size, bool bold, double kern, double wrap, bool outline) {
    static IDWriteFactory* factory = [] { IDWriteFactory* f = nullptr; DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&f)); return f; }();
    const Face f = face_named(face); Line line; line.ascent = f.ascent * size; line.descent = f.descent * size; const std::wstring t = wide(text->str); if (!factory || t.empty()) return line;
    ComPtr<IDWriteTextFormat> format; ComPtr<IDWriteTextLayout> layout; ComPtr<IDWriteTextLayout1> spaced; const DWRITE_FONT_WEIGHT weight = !bold ? DWRITE_FONT_WEIGHT_NORMAL : face == "system" ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_BOLD;
    if (FAILED(factory->CreateTextFormat(f.family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, float(size * f.scale), L"zh-CN", &format))) return line;
    format->SetWordWrapping(wrap > 0 ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (FAILED(factory->CreateTextLayout(t.c_str(), UINT32(t.size()), format.Get(), wrap > 0 ? float(wrap) : 1e6f, 1e6f, &layout))) return line;
    if (kern != 0 && SUCCEEDED(layout.As(&spaced))) spaced->SetCharacterSpacing(0, float(kern), 0, {0, UINT32(t.size())});
    DWRITE_TEXT_METRICS m{}; layout->GetMetrics(&m); line.width = m.widthIncludingTrailingWhitespace;
    if (outline) { Outliner o; UINT32 n = 0; layout->GetLineMetrics(nullptr, 0, &n); std::vector<DWRITE_LINE_METRICS> lines(n); if (n) layout->GetLineMetrics(lines.data(), n, &n); layout->Draw(nullptr, &o, 0, n ? -lines[0].baseline : 0); line.outline = std::move(o.out); }
    return line;
}
Line lay_out(const id& text, const id& a, bool outline) { const id font = a[NSFontAttributeName]; return lay_out(text, font->at(0)->str, font->at(1)->doubleValue(), font->at(2)->boolValue(), a[NSKernAttributeName]->doubleValue(), 0, outline); }
void set_line(CGContext* c, const Line& l, double x, double baseline, const CGColorValue& color) {
    Shape s; for (auto& o : l.outline) { std::vector<CGPoint> p; for (auto& q : o) p.push_back(device(c, {x + q.x, baseline - q.y})); s.add(p); } paint(c, s, color);
}
thread_local std::vector<CGContextRef> contexts(1);
}
NSGraphicsContext* NSGraphicsContext::graphicsContextWithCGContext_flipped(CGContextRef c, bool) { thread_local NSGraphicsContext g; g.CGContext = c; return &g; }
NSGraphicsContext* NSGraphicsContext::currentContext() { thread_local NSGraphicsContext g; g.CGContext = contexts.back(); return &g; }
void NSGraphicsContext::setCurrentContext(NSGraphicsContext* g) { contexts.back() = g ? g->CGContext : nullptr; }
void NSGraphicsContext::saveGraphicsState() { contexts.push_back(contexts.back()); }
void NSGraphicsContext::restoreGraphicsState() { if (contexts.size() > 1) contexts.pop_back(); }
id NSFont::monospacedSystemFontOfSize_weight(double size, double weight) { return arr({S("mono"), num(size), num(weight >= NSFontWeightSemibold)}); }
id NSFont::systemFontOfSize_weight(double size, double weight) { return arr({S("system"), num(size), num(weight >= NSFontWeightSemibold)}); }
id NSFont::fontWithName_size(const id& name, double size) { return arr({name, num(size), num(name->hasSuffix(S("Bold")))}); }
id NSColor::colorWithSRGBRed_green_blue_alpha(double r, double g, double b, double a) { return arr({num(r), num(g), num(b), num(a)}); }
void Obj::getRed_green_blue_alpha(double* r, double* g, double* b, double* a) const { double* v[] = {r, g, b, a}; for (size_t i = 0; i < 4 && i < items.size(); ++i) *v[i] = items[i]->doubleValue(); }
id Obj::colorWithAlphaComponent(double a) const { return arr({items[0], items[1], items[2], ::num(a)}); }
CGSize Obj::sizeWithAttributes(const id& a) const { const Line l = lay_out(copy(), a, false); return {l.width, l.ascent + l.descent}; }
void Obj::drawAtPoint_withAttributes(CGPoint p, const id& a) const {
    CGContextRef c = contexts.back(); if (!c) return;
    CGColorValue color; a[NSForegroundColorAttributeName]->getRed_green_blue_alpha(&color.r, &color.g, &color.b, &color.a);
    const Line l = lay_out(copy(), a, true); const id glow = a[NSShadowAttributeName]; const ShadowStyle kept = c->s.shadow;
    if (glow) { CGColorValue v; glow[S("color")]->getRed_green_blue_alpha(&v.r, &v.g, &v.b, &v.a); c->s.shadow = {{0, 0}, glow[S("blur")]->doubleValue(), v, true}; }
    set_line(c, l, p.x, p.y + l.descent, color); c->s.shadow = kept;
}

void draw_text(CGContextRef c, const id& text, double x, double y, double size, bool bold, double white) { const Line l = lay_out(text, "mono", size, bold, 0, 0, true); set_line(c, l, x, y + l.descent, {white, white, white, 1}); }
void draw_text_box(CGContextRef c, const id& text, CGRect r, double size, double white) { const Line l = lay_out(text, "mono", size, false, 0, r.size.width, true); set_line(c, l, r.origin.x, r.origin.y + r.size.height - l.ascent, {white, white, white, 1}); }
void draw_pill(CGContextRef c, const id& text, double x, double y) {
    const Line l = lay_out(text, "mono", 13, true, 0, 0, false); const CGPathData p = rounded({{x, y}, {l.width + 18, l.ascent + l.descent + 8}}, 6);
    CGContextSaveGState(c); CGContextAddPath(c, &p); CGContextSetRGBFillColor(c, .06, .06, .06, .78); CGContextFillPath(c);
    CGContextAddPath(c, &p); CGContextSetRGBStrokeColor(c, 1, 1, 1, .18); CGContextSetLineWidth(c, 1); CGContextStrokePath(c); CGContextRestoreGState(c);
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
