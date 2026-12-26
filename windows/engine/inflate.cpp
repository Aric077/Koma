#include "inflate.hpp"

namespace {
struct Huff { uint16_t count[16], sym[288]; };

struct Bits {
    const uint8_t *p, *e;
    uint32_t buf = 0;
    int n = 0;
    bool bad = false;
    int get(int k) {
        while (n < k) {
            if (p >= e) { bad = true; return 0; }
            buf |= uint32_t(*p++) << n;
            n += 8;
        }
        int v = int(buf & ((1u << k) - 1));
        buf >>= k;
        n -= k;
        return v;
    }
    int sym(const Huff& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= get(1);
            int c = h.count[len];
            if (bad) return -1;
            if (code - c < first) return h.sym[index + code - first];
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return -1;
    }
};

bool build(Huff& h, const uint8_t* len, int n) {
    uint16_t off[16]{};
    for (auto& c : h.count) c = 0;
    for (int i = 0; i < n; ++i) ++h.count[len[i]];
    int left = 1;
    for (int i = 1; i < 16; ++i) if ((left = left * 2 - h.count[i]) < 0) return false;
    for (int i = 1; i < 15; ++i) off[i + 1] = off[i] + h.count[i];
    for (int i = 0; i < n; ++i) if (len[i]) h.sym[off[len[i]]++] = uint16_t(i);
    h.count[0] = 0;
    return true;
}
}  // namespace

bool zlib_inflate(const uint8_t* src, size_t n, uint8_t* dst, size_t size) {
    static const uint16_t lbase[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const uint8_t lext[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const uint16_t dbase[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const uint8_t dext[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    if (n < 6 || (src[0] & 15) != 8 || (src[0] * 256 + src[1]) % 31 || (src[1] & 32)) return false;
    Bits b{src + 2, src + n - 4};
    size_t o = 0;
    for (bool last = false; !last;) {
        last = b.get(1);
        int type = b.get(2);
        if (b.bad || type == 3) return false;
        if (type == 0) {
            b.buf = 0;
            b.n = 0;
            if (b.e - b.p < 4) return false;
            size_t len = b.p[0] | b.p[1] << 8;
            if (len != (~(b.p[2] | b.p[3] << 8) & 0xFFFF)) return false;
            b.p += 4;
            if (size_t(b.e - b.p) < len || size - o < len) return false;
            while (len--) dst[o++] = *b.p++;
            continue;
        }
        Huff lit, dist;
        uint8_t len[320]{};
        if (type == 1) {
            for (int i = 0; i < 288; ++i) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            for (int i = 0; i < 30; ++i) len[288 + i] = 5;
            build(lit, len, 288);
            build(dist, len + 288, 30);
        } else {
            static const uint8_t order[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            int nl = b.get(5) + 257, nd = b.get(5) + 1, nc = b.get(4) + 4;
            if (nl > 286 || nd > 30) return false;
            for (int i = 0; i < nc; ++i) len[order[i]] = uint8_t(b.get(3));
            if (!build(lit, len, 19)) return false;
            for (auto& v : len) v = 0;
            for (int i = 0; i < nl + nd;) {
                int s = b.sym(lit);
                if (s < 0) return false;
                if (s < 16) { len[i++] = uint8_t(s); continue; }
                if (s == 16 && !i) return false;
                uint8_t v = s == 16 ? len[i - 1] : 0;
                int r = s == 16 ? 3 + b.get(2) : s == 17 ? 3 + b.get(3) : 11 + b.get(7);
                if (i + r > nl + nd) return false;
                while (r--) len[i++] = v;
            }
            if (!len[256] || !build(lit, len, nl) || !build(dist, len + nl, nd)) return false;
        }
        while (true) {
            int s = b.sym(lit);
            if (s < 0 || s > 285) return false;
            if (s == 256) break;
            if (s < 256) {
                if (o >= size) return false;
                dst[o++] = uint8_t(s);
                continue;
            }
            size_t l = lbase[s - 257] + b.get(lext[s - 257]);
            int ds = b.sym(dist);
            if (ds < 0 || ds > 29) return false;
            size_t d = dbase[ds] + b.get(dext[ds]);
            if (b.bad || d > o || size - o < l) return false;
            for (; l--; ++o) dst[o] = dst[o - d];
        }
    }
    uint32_t a = 1, c = 0;
    for (size_t i = 0; i < size; ++i) { a = (a + dst[i]) % 65521; c = (c + a) % 65521; }
    const uint8_t* t = src + n - 4;
    return o == size && (c << 16 | a) == (uint32_t(t[0]) << 24 | t[1] << 16 | t[2] << 8 | t[3]);
}
