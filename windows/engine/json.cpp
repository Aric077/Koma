#include "json.hpp"
#include <charconv>
#include <cstring>

static const Json null_json;

const Json& Json::operator[](const char* key) const {
    for (size_t i = 0; i < keys.size(); ++i)
        if (keys[i] == key) return items[i];
    return null_json;
}
const Json& Json::operator[](size_t i) const { return i < items.size() ? items[i] : null_json; }

struct JsonParser {
    const char *p, *e;
    void ws() { while (p < e && std::strchr(" \t\r\n", *p)) ++p; }
    bool lit(const char* s) {
        size_t n = std::strlen(s);
        if (size_t(e - p) < n || std::memcmp(p, s, n)) return false;
        p += n;
        return true;
    }
    static void utf8(std::string& s, unsigned c) {
        if (c < 0x80) s += char(c);
        else if (c < 0x800) { s += char(0xC0 | c >> 6); s += char(0x80 | (c & 63)); }
        else if (c < 0x10000) { s += char(0xE0 | c >> 12); s += char(0x80 | (c >> 6 & 63)); s += char(0x80 | (c & 63)); }
        else { s += char(0xF0 | c >> 18); s += char(0x80 | (c >> 12 & 63)); s += char(0x80 | (c >> 6 & 63)); s += char(0x80 | (c & 63)); }
    }
    bool hex(unsigned& c) {
        if (e - p < 4) return false;
        auto r = std::from_chars(p, p + 4, c, 16);
        if (r.ptr != p + 4) return false;
        p += 4;
        return true;
    }
    bool string(std::string& s) {
        if (p >= e || *p++ != '"') return false;
        while (p < e && *p != '"') {
            if (*p != '\\') { s += *p++; continue; }
            if (++p >= e) return false;
            char c = *p++;
            if (c == 'u') {
                unsigned a, b;
                if (!hex(a)) return false;
                if (a >= 0xD800 && a < 0xDC00) {
                    if (!lit("\\u") || !hex(b) || b < 0xDC00 || b > 0xDFFF) return false;
                    a = 0x10000 + ((a - 0xD800) << 10) + (b - 0xDC00);
                }
                utf8(s, a);
            } else {
                const char *from = "\"\\/bfnrt", *to = "\"\\/\b\f\n\r\t", *q = std::strchr(from, c);
                if (!q || !c) return false;
                s += to[q - from];
            }
        }
        return p < e && *p++ == '"';
    }
    bool value(Json& v, int depth) {
        ws();
        if (p >= e || depth > 64) return false;
        if (*p == '"') { v.type = Json::String; return string(v.str); }
        if (*p == '[' || *p == '{') {
            const bool obj = *p++ == '{';
            const char close = obj ? '}' : ']';
            v.type = obj ? Json::Object : Json::Array;
            ws();
            if (p < e && *p == close) { ++p; return true; }
            while (true) {
                if (obj) {
                    ws();
                    std::string k;
                    if (!string(k)) return false;
                    v.keys.push_back(std::move(k));
                    ws();
                    if (p >= e || *p++ != ':') return false;
                }
                v.items.emplace_back();
                if (!value(v.items.back(), depth + 1)) return false;
                ws();
                if (p >= e) return false;
                char c = *p++;
                if (c == close) return true;
                if (c != ',') return false;
            }
        }
        if (lit("true")) { v.type = Json::Bool; v.num = 1; return true; }
        if (lit("false")) { v.type = Json::Bool; return true; }
        if (lit("null")) return true;
        v.type = Json::Number;
        auto r = std::from_chars(p, e, v.num);
        if (r.ec != std::errc()) return false;
        p = r.ptr;
        return true;
    }
};

bool Json::parse(const std::string& text, Json& out, std::string& err) {
    JsonParser j{text.data(), text.data() + text.size()};
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) j.p += 3;
    out = Json{};
    if (j.value(out, 0) && (j.ws(), j.p == j.e)) return true;
    err = "invalid JSON at byte " + std::to_string(j.p - text.data());
    return false;
}
