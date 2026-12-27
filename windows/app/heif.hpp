// HEIC writing with the HEVC encoder of the system, and the HDR gain map for HEIC and JPEG.
#pragma once
#include "image_io.hpp"

struct GainMap { size_t w = 0, h = 0; std::vector<uint8_t> px; };          // log2(gain) / log2(kGainHeadroom), 0...255
constexpr float kGainHeadroom = 2.4f;                                     // as encode_hdr_gain_map_data in KomaImageCodec.hpp
GainMap highlight_gain_map(CGImageRef sdr);
// 10 bits for a 16 bit image when the graphics driver can encode them, otherwise 8. Nil when the PC has no HEVC encoder.
id encode_heic(CGImageRef image, double quality, const std::string& exif, const GainMap* gain, const std::string& icc, int* bits);
// Joins two finished JPEG files into one with an ISO 21496-1 and Ultra HDR gain map.
std::string join_gain_map_jpeg(const std::string& primary, const std::string& gain);
