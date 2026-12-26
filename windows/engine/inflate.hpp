// zlib stream decoder (RFC 1950/1951) for the recipe LUTs. Checks Adler-32.
#pragma once
#include <cstddef>
#include <cstdint>
bool zlib_inflate(const uint8_t* src, size_t n, uint8_t* dst, size_t size);  // size must match exactly
