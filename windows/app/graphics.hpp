// The ImageIO and CoreGraphics calls used by the reference match, selection and visual proof sources.
// Drawing contexts are RGBX, 8 bits, with the origin at the bottom left as on the Mac.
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
CGContextRef CGBitmapContextCreate(void* data, size_t w, size_t h, int bits, size_t stride, CGColorSpaceRef space, int flags);
void CGContextRelease(CGContextRef c);
CGImageRef CGBitmapContextCreateImage(CGContextRef c);
inline void CGContextSetInterpolationQuality(CGContextRef, int) {}
void CGContextDrawImage(CGContextRef c, CGRect r, CGImageRef image);
void CGContextSetRGBFillColor(CGContextRef c, double r, double g, double b, double a);
void CGContextFillRect(CGContextRef c, CGRect r);
void CGContextSetRGBStrokeColor(CGContextRef c, double r, double g, double b, double a);
void CGContextSetLineWidth(CGContextRef c, double w);
void CGContextBeginPath(CGContextRef c);
void CGContextMoveToPoint(CGContextRef c, double x, double y);
void CGContextAddLineToPoint(CGContextRef c, double x, double y);
void CGContextStrokePath(CGContextRef c);
CGImageRef CGImageCreateWithImageInRect(CGImageRef image, CGRect r);
// Text in a fixed width font; (x, y) is the lower left corner. The pill is the label background of the visual proofs.
void draw_text(CGContextRef c, const id& text, double x, double y, double size, bool bold, double white);
void draw_text_box(CGContextRef c, const id& text, CGRect box, double size, double white);
void draw_pill(CGContextRef c, const id& text, double x, double y);

std::string zlib_deflate(const uint8_t* p, size_t n);
