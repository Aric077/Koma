#include "foundation.hpp"
#undef self
#include <bcrypt.h>
#include <charconv>
#include <deque>
#include <objbase.h>
#include <shlwapi.h>
#include <thread>

std::wstring wide(const std::string& s) {
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size()));
    return w;
}
std::string utf8(const wchar_t* t, int n) {
    if (n < 0) n = int(wcslen(t));
    std::string s(WideCharToMultiByte(CP_UTF8, 0, t, n, nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, t, n, s.data(), int(s.size()), nullptr, nullptr);
    return s;
}

Obj nilObject{Cls(0)};
static id make(Cls c) { return id(new Obj(c)); }
id S(std::string t) { id v = make(cls_NSString); v->str = std::move(t); return v; }
id make_data(std::string t) { id v = make(cls_NSData); v->str = std::move(t); return v; }
id num_int(int64_t n) { id v = make(cls_NSNumber); v->whole = n; v->num = double(n); return v; }
id num_bool(bool b) { id v = num_int(b); v->flag = true; return v; }
id num_real(double d, bool single) { id v = make(cls_NSNumber); v->num = d; v->whole = std::abs(d) < 9e18 ? int64_t(d) : 0; v->real = true; v->floating = single; return v; }
id arr(std::initializer_list<id> l) { id v = make(cls_NSArray); for (auto& x : l) v->items.push_back(x); return v; }
// Numbers are keys too; a control character keeps 5 and @"5" apart.
static std::string map_key(const id& k) { return k->is(cls_NSNumber) ? "\x01" + k->stringValue()->str : k->str; }
static id key_object(const std::string& k) { return !k.empty() && k[0] == 1 ? num(atof(k.c_str() + 1)) : S(k); }
id dict(std::initializer_list<std::pair<id, id>> l) { id v = make(cls_NSDictionary); for (auto& [k, x] : l) if (x) v->map[map_key(k)] = x; return v; }
id NSNull::null() { static id v = make(cls_NSNull); return v; }
bool is_boolean(const id& v) { return v->is(cls_NSNumber) && v->flag; }
std::vector<id> iter(const id& c) {
    if (c->is(cls_NSArray)) return c->items;
    std::vector<id> out;
    for (auto& [k, v] : c->map) out.push_back(c->is(cls_NSSet) ? v : key_object(k));
    return out;
}

bool Obj::isEqual(const id& o) const {
    const Obj& b = *o.operator->();
    if (this == &b) return cls != 0;
    if (cls != b.cls || !cls) return false;
    if (is(cls_NSNumber)) return real || b.real ? num == b.num : whole == b.whole;
    if (is(cls_NSDate)) return num == b.num;
    if (is(cls_NSArray)) return std::equal(items.begin(), items.end(), b.items.begin(), b.items.end(), [](auto& x, auto& y) { return x->isEqual(y); });
    if (is(cls_NSDictionary | cls_NSSet)) return std::equal(map.begin(), map.end(), b.map.begin(), b.map.end(), [](auto& x, auto& y) { return x.first == y.first && x.second->isEqual(y.second); });
    return str == b.str;
}
bool Obj::respondsToSelector(const id&) const { return is(cls_NSNumber | cls_NSString); }   // floatValue, boolValue
id Obj::mutableCopy() const {
    if (!cls) return nullptr;
    id v = make(cls);
    v->flag = flag; v->real = real; v->floating = floating; v->whole = whole; v->num = num; v->str = str; v->items = items; v->map = map;
    return v;
}
id Obj::copy() const { return mutableCopy(); }

static std::string number_text(const Obj& o) {
    if (o.flag) return o.whole ? "1" : "0";
    if (!o.real) return std::to_string(o.whole);
    char b[40];
    auto r = o.floating ? std::to_chars(b, b + 40, float(o.num)) : std::to_chars(b, b + 40, o.num);
    return {b, r.ptr};
}
std::string Obj::description() const {
    if (!cls) return "(null)";
    if (is(cls_NSNumber)) return number_text(*this);
    if (is(cls_NSArray | cls_NSDictionary)) return NSJSONSerialization::dataWithJSONObject_options(mutableCopy(), 0)->str;
    return is(cls_NSNull) ? "<null>" : str;
}
double Obj::doubleValue() const { return is(cls_NSString) ? strtod(str.c_str(), nullptr) : num; }
int64_t Obj::integerValue() const { return is(cls_NSString) ? strtoll(str.c_str(), nullptr, 10) : whole; }
bool Obj::boolValue() const {
    if (!is(cls_NSString)) return num != 0;
    size_t i = str.find_first_not_of(" \t+-0");
    return i != str.npos && strchr("YyTt123456789", str[i]);
}
id Obj::stringValue() const { return cls ? S(description()) : id(); }

size_t Obj::length() const { return is(cls_NSData) ? str.size() : size_t(MultiByteToWideChar(CP_UTF8, 0, str.data(), int(str.size()), nullptr, 0)); }
bool Obj::hasPrefix(const id& s) const { return cls && s && str.starts_with(s->str); }
bool Obj::hasSuffix(const id& s) const { return cls && s && str.ends_with(s->str); }
bool Obj::containsString(const id& s) const { return cls && s && str.find(s->str) != str.npos; }
id Obj::stringByAppendingString(const id& s) const { return cls ? S(str + s->str) : id(); }
id Obj::substringToIndex(size_t n) const { return cls ? S(utf8(wide(str).substr(0, n))) : id(); }
id Obj::substringFromIndex(size_t n) const { return cls ? S(utf8(wide(str).substr(n))) : id(); }
NSRange Obj::rangeOfComposedCharacterSequenceAtIndex(size_t i) const {
    auto w = wide(str);
    auto joins = [&](size_t k) {   // k continues the character before it
        if (k == 0 || k >= w.size()) return false;
        WORD t = 0; GetStringTypeW(CT_CTYPE3, &w[k], 1, &t);
        return IS_LOW_SURROGATE(w[k]) || (t & (C3_NONSPACING | C3_VOWELMARK)) || w[k] == 0x200d || w[k - 1] == 0x200d || (w[k] >= 0xfe00 && w[k] <= 0xfe0f);
    };
    size_t a = i, b = i + 1;
    while (joins(a)) --a;
    while (joins(b)) ++b;
    return {a, b - a};
}
static id map_case(const std::string& s, DWORD f) { auto w = wide(s); LCMapStringEx(LOCALE_NAME_INVARIANT, f, w.data(), int(w.size()), w.data(), int(w.size()), nullptr, nullptr, 0); return S(utf8(w)); }
id Obj::lowercaseString() const { return cls ? map_case(str, LCMAP_LOWERCASE) : id(); }
id Obj::uppercaseString() const { return cls ? map_case(str, LCMAP_UPPERCASE) : id(); }
id Obj::stringByTrimmingCharactersInSet(int) const {
    if (!cls) return nullptr;
    auto w = wide(str); size_t a = 0, b = w.size();
    while (a < b && (iswspace(w[a]) || !w[a])) ++a;
    while (b > a && (iswspace(w[b - 1]) || !w[b - 1])) --b;
    return S(utf8(w.substr(a, b - a)));
}
id Obj::stringByReplacingOccurrencesOfString_withString(const id& a, const id& b) const {
    std::string s = str;
    for (size_t i = 0; (i = s.find(a->str, i)) != s.npos; i += b->str.size()) s.replace(i, a->str.size(), b->str);
    return S(s);
}
id Obj::dataUsingEncoding(int) const { return cls ? make_data(str) : id(); }

static bool sep(char c) { return c == '\\' || c == '/'; }
static size_t name_at(const std::string& s) { size_t i = s.size(); while (i && !sep(s[i - 1])) --i; return i; }
static size_t dot_at(const std::string& s) { size_t n = name_at(s), d = s.rfind('.'); return d == s.npos || d <= n ? s.size() : d; }
id Obj::lastPathComponent() const {
    if (!cls) return nullptr;
    std::string s = str;
    while (s.size() > 1 && sep(s.back())) s.pop_back();
    return S(s.substr(name_at(s)));
}
id Obj::pathExtension() const { if (!cls) return nullptr; size_t d = dot_at(str); return S(d < str.size() ? str.substr(d + 1) : ""); }
id Obj::stringByDeletingPathExtension() const { return cls ? S(str.substr(0, dot_at(str))) : id(); }
id Obj::stringByDeletingLastPathComponent() const {
    if (!cls) return nullptr;
    size_t n = name_at(str);
    if (n && !(n == 3 && str[1] == ':')) --n;   // keep C:\ whole
    return S(str.substr(0, n));
}
id Obj::stringByAppendingPathComponent(const id& c) const {
    if (!cls) return nullptr;
    std::string add = c->str;
    std::replace(add.begin(), add.end(), '/', '\\');
    return S(str.empty() || sep(str.back()) ? str + add : str + "\\" + add);
}
id Obj::stringByAppendingPathExtension(const id& e) const { return cls ? S(str + "." + e->str) : id(); }
id Obj::stringByStandardizingPath() const {
    if (!cls) return nullptr;
    auto w = wide(str); wchar_t out[32768];
    DWORD n = GetFullPathNameW(w.c_str(), 32768, out, nullptr);
    std::string s = n && n < 32768 ? utf8(out) : str;
    while (s.size() > 3 && sep(s.back())) s.pop_back();
    return S(s);
}
id Obj::url(const id& p) const { if (!p) return nullptr; id v = make(cls_NSURL); v->str = p->str; return v; }
id Obj::path() const { return cls ? S(str) : id(); }
bool Obj::getResourceValue_forKey(id* v, const id&) const { bool d = false; NSFileManager::defaultManager()->fileExistsAtPath_isDirectory(path(), &d); *v = num_bool(d); return true; }

id Obj::get(const id& k) const { if (!is(cls_NSDictionary) || !k) return nullptr; auto i = map.find(map_key(k)); return i == map.end() ? id() : i->second; }
id Obj::at(size_t i) const { return i < items.size() ? items[i] : id(); }
void Obj::set(const id& k, const id& v) { if (!is(cls_NSDictionary)) return; if (v) map[map_key(k)] = v; else map.erase(map_key(k)); }
id Obj::allKeys() const { id v = arr({}); for (auto& [k, x] : map) v->items.push_back(key_object(k)); return v; }
id Obj::allValues() const { id v = arr({}); for (auto& [k, x] : map) v->items.push_back(x); return v; }
id Obj::firstObject() const { return items.empty() ? id() : items.front(); }
id Obj::lastObject() const { return items.empty() ? id() : items.back(); }
void Obj::addObject(const id& v) { if (is(cls_NSSet)) map[map_key(v)] = v; else if (cls) items.push_back(v); }
bool Obj::containsObject(const id& v) const { return is(cls_NSSet) ? map.count(map_key(v)) > 0 : indexOfObject(v) != NSNotFound; }
size_t Obj::indexOfObject(const id& v) const { for (size_t i = 0; i < items.size(); ++i) if (items[i]->isEqual(v)) return i; return NSNotFound; }
id Obj::subarrayWithRange(NSRange r) const { id v = arr({}); v->items.assign(items.begin() + r.location, items.begin() + r.location + r.length); return v; }
id Obj::componentsJoinedByString(const id& s) const { std::string t; for (size_t i = 0; i < items.size(); ++i) t += (i ? s->str : "") + items[i]->description(); return S(t); }
void Obj::sortUsingSelector(const id&) { std::stable_sort(items.begin(), items.end(), [](auto& a, auto& b) { return StrCmpLogicalW(wide(a->str).c_str(), wide(b->str).c_str()) < 0; }); }

void Obj::removeObjectForKey(const id& k) { map.erase(map_key(k)); }
id Obj::sortedArrayUsingSelector(const id&) const { id v = copy()->mutableCopy(); std::stable_sort(v->items.begin(), v->items.end(), [](auto& a, auto& b) { return a->compare(b) < 0; }); return v; }
void Obj::sortUsingComparator(const std::function<int(id, id)>& f) { std::stable_sort(items.begin(), items.end(), [&](auto& a, auto& b) { return f(a, b) < 0; }); }
int Obj::compare(const id& o) const {
    if (is(cls_NSString)) { const std::wstring a = wide(str), b = wide(o->str); return a < b ? -1 : a > b; }
    const double a = doubleValue(), b = o->doubleValue(); return a < b ? -1 : a > b;
}
bool Obj::isSubsetOfSet(const id& s) const { for (auto& [k, v] : map) if (!s->map.count(k)) return false; return true; }
id Obj::valueForKey(const id& key) const { id out = arr({}); for (auto& v : items) out->items.push_back(elvis(v[key], NSNull::null())); return out; }
NSRange Obj::rangeOfString(const id& s) const { const size_t at = str.find(s->str); return at == str.npos ? NSRange{NSNotFound, 0} : NSRange{wide(str.substr(0, at)).size(), s->length()}; }
id Obj::base64EncodedStringWithOptions(int) const {
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; std::string o; o.reserve(str.size() / 3 * 4 + 4); const size_t n = str.size();
    for (size_t i = 0; i < n; i += 3) {
        auto b = [&](size_t k) { return k < n ? uint32_t(uint8_t(str[k])) : 0u; }; const uint32_t v = b(i) << 16 | b(i + 1) << 8 | b(i + 2);
        o += t[v >> 18]; o += t[v >> 12 & 63]; o += i + 1 < n ? t[v >> 6 & 63] : '='; o += i + 2 < n ? t[v & 63] : '=';
    }
    return S(std::move(o));
}
id NSData::initWithBase64EncodedString_options(const id& s, int) const {
    std::string o; uint32_t v = 0; int have = 0;
    for (unsigned char c : s->str) {
        const int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (d < 0) continue;
        v = v << 6 | uint32_t(d); if ((have += 6) >= 8) { have -= 8; o += char(v >> have); }
    }
    return o.empty() ? id() : make_data(std::move(o));
}
id Obj::URLByResolvingSymlinksInPath() const {
    HANDLE h = CreateFileW(wide(str).c_str(), 0, 7, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr); if (h == INVALID_HANDLE_VALUE) return copy();
    std::wstring p(32768, 0); const DWORD n = GetFinalPathNameByHandleW(h, p.data(), DWORD(p.size()), VOLUME_NAME_DOS); CloseHandle(h);
    if (!n || n >= p.size()) return copy();
    p.resize(n); if (p.starts_with(L"\\\\?\\UNC\\")) p = L"\\\\" + p.substr(8); else if (p.starts_with(L"\\\\?\\")) p.erase(0, 4);
    return url(S(utf8(p)));
}

std::string format(const std::string& f, const std::vector<FormatArg>& args) {
    std::string out; size_t n = 0;
    for (size_t i = 0; i < f.size(); ++i) {
        if (f[i] != '%') { out += f[i]; continue; }
        if (f[++i] == '%') { out += '%'; continue; }
        std::string spec = "%";
        while (i < f.size() && strchr("-+ #0123456789.", f[i])) spec += f[i++];
        while (i < f.size() && strchr("hlqzjt", f[i])) ++i;
        if (n >= args.size()) break;
        const FormatArg& a = args[n++];
        char b[512]; char c = f[i];
        if (c == '@') { out += a.o->description(); continue; }
        if (c == 's') { out += a.p ? a.p : "(null)"; continue; }
        if (strchr("feEgG", c)) snprintf(b, sizeof b, (spec + c).c_str(), a.k == FormatArg::D ? a.d : double(a.i));
        else snprintf(b, sizeof b, (spec + "ll" + c).c_str(), a.i);
        out += b;
    }
    return out;
}

static std::string read_file(const std::string& path, bool& ok) {
    std::string s; ok = false;
    HANDLE h = CreateFileW(wide(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return s;
    LARGE_INTEGER n{}; GetFileSizeEx(h, &n); s.resize(size_t(n.QuadPart));
    size_t at = 0; DWORD got = 0;
    while (at < s.size() && ReadFile(h, s.data() + at, DWORD(std::min<size_t>(s.size() - at, 1 << 26)), &got, nullptr) && got) at += got;
    CloseHandle(h);
    ok = at == s.size();
    return s;
}
id NSData::dataWithContentsOfFile(const id& p) { bool ok; auto s = read_file(p->str, ok); return ok ? make_data(std::move(s)) : id(); }
id NSString::stringWithContentsOfFile_encoding(const id& p, int) { bool ok; auto s = read_file(p->str, ok); return ok ? S(std::move(s)) : id(); }
bool Obj::writeToFile_atomically(const id& path, bool) const {
    if (!cls || !path) return false;
    auto to = wide(path->str), tmp = to + L".tmp-" + std::to_wstring(GetCurrentThreadId());
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    for (size_t at = 0; ok && at < str.size();) { DWORD n = 0; ok = WriteFile(h, str.data() + at, DWORD(std::min<size_t>(str.size() - at, 1 << 26)), &n, nullptr) && n; at += n; }
    ok = FlushFileBuffers(h) && ok;
    CloseHandle(h);
    ok = ok && MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}

id make_date(double t) { id v = make(cls_NSDate); v->num = t; return v; }
static double unix_time(FILETIME f) { return double(int64_t((uint64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) - 116444736000000000ull)) / 1e7; }
id NSDate::date() { FILETIME f; GetSystemTimePreciseAsFileTime(&f); return make_date(unix_time(f)); }
id NSDateFormatter::stringFromDate(const id& d) const {
    time_t t = time_t(d->num); tm v{}; localtime_s(&v, &t);
    std::string s = dateFormat->str; char b[8];
    auto put = [&](const char* key, int n, const char* f) { size_t i = s.find(key); if (i != s.npos) { snprintf(b, 8, f, n); s.replace(i, strlen(key), b); } };
    put("yyyy", v.tm_year + 1900, "%04d"); put("MM", v.tm_mon + 1, "%02d"); put("dd", v.tm_mday, "%02d");
    put("HH", v.tm_hour, "%02d"); put("mm", v.tm_min, "%02d"); put("ss", v.tm_sec, "%02d");
    return S(s);
}
id NSUUID::UUID() { GUID g; (void)CoCreateGuid(&g); wchar_t b[40]; StringFromGUID2(g, b, 40); return S(utf8(b + 1, 36)); }
bool is_uuid(const id& t) { GUID g; return t && t->str.size() == 36 && SUCCEEDED(CLSIDFromString((L"{" + wide(t->str) + L"}").c_str(), &g)); }
NSScanner* NSScanner::scannerWithString(const id& s) { thread_local NSScanner n; n.text = s->str; n.at = n.text.data(); n.end = n.at + n.text.size(); return &n; }
bool NSScanner::scanHexInt(unsigned* v) { char* e; const unsigned long x = strtoul(at, &e, 16); if (e == at) return false; at = e; if (v) *v = unsigned(x); return true; }
bool NSScanner::scanFloat(float* v) { char* e; float x = strtof(at, &e); if (e == at) return false; at = e; if (v) *v = x; return true; }
bool NSScanner::atEnd() const { return !at[strspn(at, " \t\r\n")]; }

namespace {
struct Parser {
    const char* p; const char* e; int depth = 0; bool bad = false;
    void ws() { while (p < e && strchr(" \t\r\n", *p) && *p) ++p; }
    bool eat(char c) { ws(); if (p < e && *p == c) { ++p; return true; } return false; }
    id fail() { bad = true; return nullptr; }
    bool text(std::string& out) {
        while (p < e && *p != '"') {
            if (static_cast<unsigned char>(*p) < 32) return false;
            if (*p != '\\') { out += *p++; continue; }
            if (++p >= e) return false;
            char c = *p++;
            if (c == 'u') {
                auto hex = [&] { unsigned v = 0; if (e - p < 4) return 0u; std::from_chars(p, p + 4, v, 16); p += 4; return v; };
                wchar_t w[2] = {wchar_t(hex()), 0}; int n = 1;
                if (IS_HIGH_SURROGATE(w[0]) && e - p >= 6 && p[0] == '\\' && p[1] == 'u') { p += 2; w[1] = wchar_t(hex()); n = 2; }
                out += utf8(w, n);
            } else { const char* k = strchr("n\nt\tr\rb\bf\f\"\"\\\\//", c); if (!k) return false; out += k[1]; }
        }
        return p < e && *p++ == '"';
    }
    id value() {
        ws();
        if (p >= e || ++depth > 200) return fail();
        struct Up { int& d; ~Up() { --d; } } up{depth};
        if (*p == '{') {
            ++p; id v = dict({}); if (eat('}')) return v;
            do { std::string k; if (!eat('"') || !text(k) || !eat(':')) return fail(); id x = value(); if (bad) return nullptr; v->map[k] = x; } while (eat(','));
            return eat('}') ? v : fail();
        }
        if (*p == '[') { ++p; id v = arr({}); if (eat(']')) return v; do { id x = value(); if (bad) return nullptr; v->items.push_back(x); } while (eat(',')); return eat(']') ? v : fail(); }
        if (*p == '"') { ++p; std::string s; return text(s) ? S(s) : fail(); }
        auto word = [&](const char* w) { size_t n = strlen(w); if (size_t(e - p) < n || memcmp(p, w, n)) return false; p += n; return true; };
        if (word("true")) return num_bool(true);
        if (word("false")) return num_bool(false);
        if (word("null")) return NSNull::null();
        const char* q = p; while (q < e && *q && strchr("+-0123456789.eE", *q)) ++q;
        if (q == p) return fail();
        int64_t n; auto r = std::from_chars(p, q, n);
        if (r.ec == std::errc() && r.ptr == q) { p = q; return num_int(n); }
        double d; auto s = std::from_chars(p, q, d);
        if (s.ec != std::errc() || s.ptr != q) return fail();
        p = q; return num_real(d, false);
    }
};
void quote(std::string& o, const std::string& s) {
    o += '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 32 || c == 0x7f) { char b[8]; snprintf(b, 8, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    o += '"';
}
bool write(std::string& o, const id& v, bool pretty, int level) {
    auto line = [&](int n) { if (pretty) { o += '\n'; o.append(size_t(n) * 2, ' '); } };
    if (v->is(cls_NSString)) quote(o, v->str);
    else if (v->is(cls_NSNull)) o += "null";
    else if (v->is(cls_NSNumber)) { if (v->flag) o += v->whole ? "true" : "false"; else if (!isfinite(v->num)) return false; else o += number_text(*v.get()); }
    else if (v->is(cls_NSArray)) {
        o += '['; bool first = true;
        for (auto& x : v->items) { if (!first) o += ','; first = false; line(level + 1); if (!write(o, x, pretty, level + 1)) return false; }
        if (!first) line(level); o += ']';
    } else if (v->is(cls_NSDictionary)) {
        o += '{'; bool first = true;
        for (auto& [k, x] : v->map) { if (!first) o += ','; first = false; line(level + 1); quote(o, k); o += pretty ? " : " : ":"; if (!write(o, x, pretty, level + 1)) return false; }
        if (!first) line(level); o += '}';
    } else return false;
    return true;
}
}
id NSJSONSerialization::JSONObjectWithData_options(const id& d, int options) {
    if (!d) return nullptr;
    Parser q{d->str.data(), d->str.data() + d->str.size()};
    id v = q.value(); q.ws();
    return q.bad || q.p != q.e || (!(options & NSJSONReadingFragmentsAllowed) && !v->is(cls_NSArray | cls_NSDictionary)) ? id() : v;
}
id NSJSONSerialization::dataWithJSONObject_options(const id& v, int o) { std::string s; return write(s, v, o & NSJSONWritingPrettyPrinted, 0) ? make_data(std::move(s)) : id(); }
bool NSJSONSerialization::isValidJSONObject(const id& v) { std::string s; return v->is(cls_NSArray | cls_NSDictionary) && write(s, v, false, 0); }

const id NSFileModificationDate = S("mtime"), NSFilePosixPermissions = S("mode"), NSURLIsDirectoryKey = S("dir"), NSURLIsHiddenKey = S("hidden"), NSFileTypeRegular = S("file");
unsigned long long Obj::fileSize() const { return get(S("size"))->whole; }
id Obj::fileModificationDate() const { return get(NSFileModificationDate); }
id Obj::fileType() const { return get(S("type")); }
NSFileManager* NSFileManager::defaultManager() { static NSFileManager m; return &m; }
bool NSFileManager::fileExistsAtPath_isDirectory(const id& p, bool* dir) {
    DWORD a = p ? GetFileAttributesW(wide(p->str).c_str()) : INVALID_FILE_ATTRIBUTES;
    if (dir) *dir = a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
    return a != INVALID_FILE_ATTRIBUTES;
}
bool NSFileManager::fileExistsAtPath(const id& p) { return fileExistsAtPath_isDirectory(p, nullptr); }
bool NSFileManager::isReadableFileAtPath(const id& p) {
    if (!p) return false;
    HANDLE h = CreateFileW(wide(p->str).c_str(), GENERIC_READ, 7, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return h != INVALID_HANDLE_VALUE;
}
id NSFileManager::attributesOfItemAtPath(const id& p) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!p || !GetFileAttributesExW(wide(p->str).c_str(), GetFileExInfoStandard, &a)) return nullptr;
    return dict({{S("size"), num_int(int64_t(uint64_t(a.nFileSizeHigh) << 32 | a.nFileSizeLow))}, {NSFileModificationDate, make_date(unix_time(a.ftLastWriteTime))},
                 {S("type"), a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? S("dir") : NSFileTypeRegular}});
}
bool NSFileManager::createDirectoryAtPath_withIntermediateDirectories_attributes(const id& p, bool parents, const id&) {
    if (!p || p->str.empty()) return false;
    bool dir;
    if (parents && fileExistsAtPath_isDirectory(p, &dir)) return dir;
    if (CreateDirectoryW(wide(p->str).c_str(), nullptr)) return true;
    if (!parents || GetLastError() != ERROR_PATH_NOT_FOUND) return false;
    id up = p->stringByDeletingLastPathComponent();
    return up->str != p->str && createDirectoryAtPath_withIntermediateDirectories_attributes(up, true, nullptr) && CreateDirectoryW(wide(p->str).c_str(), nullptr);
}
bool NSFileManager::moveItemAtPath_toPath(const id& a, const id& b) { return a && b && MoveFileExW(wide(a->str).c_str(), wide(b->str).c_str(), MOVEFILE_WRITE_THROUGH); }
bool NSFileManager::copyItemAtPath_toPath(const id& a, const id& b) { return a && b && CopyFileW(wide(a->str).c_str(), wide(b->str).c_str(), TRUE); }
bool NSFileManager::contentsEqualAtPath_andPath(const id& a, const id& b) { bool x, y; auto s = read_file(a->str, x), t = read_file(b->str, y); return x && y && s == t; }
// Used only for this app's own staging folders and cache files.
bool NSFileManager::removeItemAtPath(const id& p) {
    if (!p || p->str.size() < 4) return false;
    auto w = wide(p->str); DWORD a = GetFileAttributesW(w.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return false;
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return DeleteFileW(w.c_str());
    if (!(a & FILE_ATTRIBUTE_REPARSE_POINT)) for (auto& n : iter(contentsOfDirectoryAtPath(p))) removeItemAtPath(p->stringByAppendingPathComponent(n));
    return RemoveDirectoryW(w.c_str());
}
static void scan(const std::wstring& dir, bool deep, bool hidden, id& out, const id& base) {
    WIN32_FIND_DATAW f; HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &f, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = f.cFileName;
        if (n == L"." || n == L".." || (!hidden && (f.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))) continue;
        if (!deep) { out->items.push_back(S(utf8(n))); continue; }
        if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out->items.push_back(nilObject.url(S(utf8(dir + L"\\" + n))));
        else if (!(f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && n[0] != L'.') scan(dir + L"\\" + n, true, hidden, out, base);
    } while (FindNextFileW(h, &f));
    FindClose(h);
}
id NSFileManager::contentsOfDirectoryAtPath(const id& p) { id v = arr({}); if (p) scan(wide(p->str), false, true, v, p); return v; }
id NSFileManager::enumeratorAtURL_includingPropertiesForKeys_options_errorHandler(const id& u, const id&, int, std::nullptr_t) {
    id v = arr({}); std::string s = u->str; while (!s.empty() && sep(s.back())) s.pop_back(); scan(wide(s), true, false, v, u); return v;
}

NSUserDefaults* NSUserDefaults::standardUserDefaults() { static NSUserDefaults d; return &d; }
id NSUserDefaults::objectForKey(const id& k) { std::lock_guard l(mu); return NSJSONSerialization::JSONObjectWithData_options(NSData::dataWithContentsOfFile(file), 0)[k]; }
void NSUserDefaults::setObject_forKey(const id& v, const id& k) {
    std::lock_guard l(mu);
    if (!file) return;
    id all = NSJSONSerialization::JSONObjectWithData_options(NSData::dataWithContentsOfFile(file), 0);
    if (!all->is(cls_NSDictionary)) all = dict({});
    all->set(k, v);
    NSJSONSerialization::dataWithJSONObject_options(all, NSJSONWritingPrettyPrinted)->writeToFile_atomically(file, true);
}

struct Queue {
    std::mutex m; std::condition_variable c; std::deque<dispatch_block_t> work; int idle = 0, threads = 0, limit = 1;
    HWND window = nullptr; UINT message = 0;
    void run() {
        (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;) {
            dispatch_block_t f;
            { std::unique_lock l(m); ++idle; c.wait(l, [&] { return !work.empty(); }); --idle; f = std::move(work.front()); work.pop_front(); }
            f();
        }
    }
};
static Queue mainQueue;
dispatch_queue_t dispatch_queue_create(const char*, int threads) { auto q = new Queue; q->limit = threads; return q; }
dispatch_queue_t dispatch_get_main_queue() { return &mainQueue; }
dispatch_queue_t dispatch_get_global_queue(int, int) { static dispatch_queue_t q = dispatch_queue_create("global", 8); return q; }
void dispatch_async(dispatch_queue_t q, dispatch_block_t f) {
    std::lock_guard l(q->m);
    q->work.push_back(std::move(f));
    if (q == &mainQueue) { if (q->window) PostMessageW(q->window, q->message, 0, 0); }
    else if (int(q->work.size()) > q->idle && q->threads < q->limit) { ++q->threads; std::thread([q] { q->run(); }).detach(); }
    else q->c.notify_one();
}
void dispatch_sync(dispatch_queue_t q, const dispatch_block_t& f) {
    std::promise<void> done;
    dispatch_async(q, [&] { try { f(); done.set_value(); } catch (...) { done.set_exception(std::current_exception()); } });
    done.get_future().get();
}
void dispatch_after(int64_t ns, dispatch_queue_t q, dispatch_block_t f) {
    std::thread([=] { std::this_thread::sleep_for(std::chrono::nanoseconds(ns)); dispatch_async(q, f); }).detach();
}
void main_queue_attach(HWND w, UINT msg) { std::lock_guard l(mainQueue.m); mainQueue.window = w; mainQueue.message = msg; if (!mainQueue.work.empty()) PostMessageW(w, msg, 0, 0); }
void main_queue_drain() {
    for (;;) {
        dispatch_block_t f;
        { std::lock_guard l(mainQueue.m); if (mainQueue.work.empty()) return; f = std::move(mainQueue.work.front()); mainQueue.work.pop_front(); }
        f();
    }
}

CGColorSpaceRef CGColorSpaceCreateWithName(ColorName n) { static const ColorName all[] = {kCGColorSpaceSRGB, kCGColorSpaceDisplayP3, kCGColorSpaceAdobeRGB1998, kCGColorSpaceROMMRGB}; return &all[n]; }
