// The ImageIO and CoreGraphics calls used by the reference match, selection and visual proof sources.
// Drawing contexts are opaque RGBX, 8 or 16 bits, with the origin at the bottom left as on the Mac.
#pragma once
#include "image_io.hpp"

struct CGImageSource { std::string path; id data; };
using CGImageSourceRef = CGImageSource*;
extern const id kCGImageSourceCreateThumbnailFromImageAlways, kCGImageSourceCreateThumbnailWithTransform, kCGImageSourceThumbnailMaxPixelSize,
    kCGImagePropertyPixelWidth, kCGImagePropertyPixelHeight, kCGImagePropertyProfileName;
CGImageSourceRef CGImageSourceCreateWithURL(const id& url, std::nullptr_t);
CGImageSourceRef CGImageSourceCreateWithData(const id& data, std::nullptr_t);
// Display P3, 16 bits, upright. A RAW file gives its embedded preview, or nil when it has none that is large enough.
CGImageRef CGImageSourceCreateThumbnailAtIndex(CGImageSourceRef s, size_t, const id& options);
CGImageRef CGImageSourceCreateImageAtIndex(CGImageSourceRef s, size_t, std::nullptr_t);
id CGImageSourceCopyPropertiesAtIndex(CGImageSourceRef s, size_t, std::nullptr_t);
inline void CFRelease(CGImageSourceRef s) { delete s; }
inline id CFBridgingRelease(const id& v) { return v; }

struct CGContext;
using CGContextRef = CGContext*;
enum { kCGImageAlphaPremultipliedLast = 0, kCGBitmapByteOrder32Big = 0, kCGInterpolationMedium = 0, kCGInterpolationHigh = 0 };
enum CGBlendMode { kCGBlendModeNormal, kCGBlendModeScreen };
struct CGColorValue { double r = 0, g = 0, b = 0, a = 1; };               // sRGB
using CGColorRef = const CGColorValue*;
struct CGPathData { std::vector<std::vector<CGPoint>> lines; std::vector<bool> closed; };
using CGMutablePathRef = CGPathData*; using CGPathRef = const CGPathData*;
struct CGGradientData { ColorName space; CGColorValue from, to; };
using CGGradientRef = const CGGradientData*;
constexpr CGPoint CGPointZero{}, NSZeroPoint{}; constexpr CGSize CGSizeZero{};
constexpr double kPi2 = 1.57079632679489661923;
#ifndef M_PI_2
#define M_PI_2 kPi2
#endif
inline CGPoint CGPointMake(double x, double y) { return {x, y}; }
inline CGPoint NSMakePoint(double x, double y) { return {x, y}; }
inline CGRect CGRectInset(CGRect r, double x, double y) { return {{r.origin.x + x, r.origin.y + y}, {r.size.width - 2 * x, r.size.height - 2 * y}}; }
inline double CGRectGetMaxX(CGRect r) { return r.origin.x + r.size.width; }
inline double CGRectGetMaxY(CGRect r) { return r.origin.y + r.size.height; }
inline double CGRectGetMidY(CGRect r) { return r.origin.y + r.size.height / 2; }

// 8 or 16 bits per channel. A null data pointer lets the context own its pixels.
CGContextRef CGBitmapContextCreate(void* data, size_t w, size_t h, int bits, size_t stride, CGColorSpaceRef space, int flags);
CGContextRef cf_create_canvas_context(size_t w, size_t h, bool bits16, CGImageRef photo, CGColorSpaceRef* space = nullptr);   // in the photo's space
void CGContextRelease(CGContextRef c);
CGImageRef CGBitmapContextCreateImage(CGContextRef c);
inline void CGContextSetInterpolationQuality(CGContextRef, int) {}
void CGContextSaveGState(CGContextRef c);
void CGContextRestoreGState(CGContextRef c);
void CGContextTranslateCTM(CGContextRef c, double x, double y);
void CGContextScaleCTM(CGContextRef c, double x, double y);
void CGContextRotateCTM(CGContextRef c, double angle);
void CGContextSetBlendMode(CGContextRef c, CGBlendMode mode);
void CGContextSetShadowWithColor(CGContextRef c, CGSize offset, double blur, CGColorRef color);
void CGContextSetFillColorWithColor(CGContextRef c, CGColorRef color);
void CGContextSetFillColorWithColor(CGContextRef c, const id& color);
void CGContextSetRGBFillColor(CGContextRef c, double r, double g, double b, double a);
void CGContextSetRGBStrokeColor(CGContextRef c, double r, double g, double b, double a);
void CGContextSetLineWidth(CGContextRef c, double w);
void CGContextDrawImage(CGContextRef c, CGRect r, CGImageRef image);
void CGContextFillRect(CGContextRef c, CGRect r);
void CGContextStrokeRect(CGContextRef c, CGRect r);
void CGContextFillEllipseInRect(CGContextRef c, CGRect r);
void CGContextBeginPath(CGContextRef c);
void CGContextMoveToPoint(CGContextRef c, double x, double y);
void CGContextAddLineToPoint(CGContextRef c, double x, double y);
void CGContextAddArc(CGContextRef c, double x, double y, double r, double from, double to, int clockwise);
void CGContextClosePath(CGContextRef c);
void CGContextAddPath(CGContextRef c, CGPathRef p);
void CGContextFillPath(CGContextRef c);
void CGContextStrokePath(CGContextRef c);
void CGContextClip(CGContextRef c);
void CGContextDrawLinearGradient(CGContextRef c, CGGradientRef g, CGPoint from, CGPoint to, int);
CGGradientRef CGGradientCreateWithColorComponents(CGColorSpaceRef space, const double* components, const double* stops, size_t n);   // two colours, stops 0 and 1
inline void CGGradientRelease(CGGradientRef g) { delete g; }
inline CGMutablePathRef CGPathCreateMutable() { return new CGPathData; }
CGPathRef CGPathCreateWithRoundedRect(CGRect r, double rx, double ry, std::nullptr_t);
void CGPathMoveToPoint(CGMutablePathRef p, std::nullptr_t, double x, double y);
void CGPathAddLineToPoint(CGMutablePathRef p, std::nullptr_t, double x, double y);
void CGPathAddEllipseInRect(CGMutablePathRef p, std::nullptr_t, CGRect r);
void CGPathCloseSubpath(CGMutablePathRef p);
inline void CGPathRelease(CGPathRef p) { delete p; }
inline CGColorRef CGColorCreate(CGColorSpaceRef, const double* v) { return new CGColorValue{v[0], v[1], v[2], v[3]}; }
inline void CGColorRelease(CGColorRef c) { delete c; }
inline CGColorRef cf_create_srgb_color(double r, double g, double b, double a) { return new CGColorValue{r, g, b, a}; }
inline void cf_set_srgb_fill(CGContextRef c, double r, double g, double b, double a) { CGContextSetRGBFillColor(c, r, g, b, a); }
inline void cf_set_srgb_stroke(CGContextRef c, double r, double g, double b, double a) { CGContextSetRGBStrokeColor(c, r, g, b, a); }
CGImageRef CGImageCreateWithImageInRect(CGImageRef image, CGRect r);
void backdrop(CGContextRef ctx, CGImageRef image, CGRect canvas, double radius, CGColorSpaceRef space, bool bits16);
// Images travel in dictionaries as numbers; the caller keeps them alive.
inline id image_id(CGImageRef m) { return num(int64_t(reinterpret_cast<intptr_t>(m))); }
inline CGImageRef image_of(const id& v) { return reinterpret_cast<CGImageRef>(intptr_t(v->integerValue())); }

// Text with attributes, as in AppKit. Colours and fonts are plain values.
extern const id NSFontAttributeName, NSForegroundColorAttributeName, NSKernAttributeName, NSShadowAttributeName;
constexpr double NSFontWeightRegular = 0, NSFontWeightMedium = .23, NSFontWeightSemibold = .3, NSFontWeightBold = .4;
struct NSFont { static id monospacedSystemFontOfSize_weight(double size, double weight), systemFontOfSize_weight(double size, double weight), fontWithName_size(const id& name, double size); };
struct NSColor { static id colorWithSRGBRed_green_blue_alpha(double r, double g, double b, double a); };
struct NSColorSpace { static int sRGBColorSpace() { return 0; } };
struct NSGraphicsContext { CGContextRef CGContext = nullptr; static NSGraphicsContext* graphicsContextWithCGContext_flipped(CGContextRef c, bool); static NSGraphicsContext* currentContext();
    static void setCurrentContext(NSGraphicsContext* g); static void saveGraphicsState(); static void restoreGraphicsState(); };
// Text in a fixed width font; (x, y) is the lower left corner. The pill is the label background of the visual proofs.
void draw_text(CGContextRef c, const id& text, double x, double y, double size, bool bold, double white);
void draw_text_box(CGContextRef c, const id& text, CGRect box, double size, double white);
void draw_pill(CGContextRef c, const id& text, double x, double y);

std::string zlib_deflate(const uint8_t* p, size_t n);
