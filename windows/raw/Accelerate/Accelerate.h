// Stand-in for the one vImage call in raw/main.cpp, so that file builds unchanged.
#pragma once
#include "../../app/resample.hpp"
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <cstdio>
#include <windows.h>
struct vImage_Buffer { void* data; size_t height, width, rowBytes; };
enum { kvImageHighQualityResampling = 0 };
inline int vImageScale_ARGBFFFF(const vImage_Buffer* s, const vImage_Buffer* d, void*, int) {
    auto out = lanczos(static_cast<const float*>(s->data), s->width, s->height, d->width, d->height,
                       double(d->width) / s->width, double(d->height) / s->height);
    memcpy(d->data, out.data(), out.size() * sizeof(float));
    return 0;
}
static const int binaryOutput = _setmode(_fileno(stdout), _O_BINARY);
#undef small   // windows.h
