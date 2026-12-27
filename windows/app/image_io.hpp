// Photo files: decoding to linear light, EXIF, thumbnails and the export encoders.
#pragma once
#include "foundation.hpp"
#include "chromafilm_metal.h"

struct ExifTag { uint16_t type; uint32_t count; std::string data; };   // little endian values
struct Exif {
    std::map<uint16_t, ExifTag> image, photo, gps;
    int width = 0, height = 0;                                         // before orientation
    std::vector<std::pair<size_t, size_t>> jpegs;                      // embedded previews: offset, length
    std::string text(bool photoDir, uint16_t tag) const;
    double number(bool photoDir, uint16_t tag) const;
    int orientation() const { int o = int(number(false, 0x112)); return o >= 1 && o <= 8 ? o : 1; }
    std::string captured() const;                                      // "YYYY:MM:DD HH:MM:SS" or empty
};
Exif read_exif(const std::string& path);
id thumbnail_jpeg(const std::string& path, int edge);                  // nil when only a full RAW decode can provide one
id shrink_jpeg(const id& jpeg, int edge);

id encode_rgba8_jpeg(const uint8_t* rgba, uint32_t w, uint32_t h, float quality, ColorName space);
id encode_image(CGImageRef image, const std::string& format, double quality, const std::string& exif, bool gainMap = false, int* bits = nullptr);   // bits: what the file holds
std::string export_exif(const std::string& source, size_t w, size_t h, bool stripGPS);
CGImageRef image_from_file(const std::string& path, uint32_t edge);      // Display P3, 16 bits, upright; edge 0 keeps the size
CGImageRef image_from_data(const id& data, uint32_t edge);
std::string image_profile_name(const std::string& path);
CGImageRef convert_image(CGImageRef image, size_t w, size_t h, ColorName space);
extern const char* const kKomaVersion;
