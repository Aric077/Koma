// Koma for Windows: the original application sources in their generated C++ form, plus the
// parts that depend on the operating system.
#include "foundation.hpp"
#include "shell.hpp"
#include "image_io.hpp"
#include "graphics.hpp"
#include "ai.hpp"
#include "../engine/inflate.hpp"
#include <bcrypt.h>
#include <numbers>
#include <wincrypt.h>
#include <cerrno>
#include <ctime>
#include <array>
#include <shellapi.h>
#include <shlobj.h>
#include <winsqlite/winsqlite3.h>
#include <fcntl.h>
#include <io.h>
#define arc4random() ([] { uint32_t v = 0; BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&v), 4, BCRYPT_USE_SYSTEM_PREFERRED_RNG); return v; }())
#define strncasecmp _strnicmp
#define KOMA_USE_METAL_CANVAS 1
#ifndef ESTALE
#define ESTALE 116
#endif
inline tm* localtime_r(const time_t* t, tm* out) { return localtime_s(out, t) ? nullptr : out; }

#include "KomaLensDB.hpp"
#include "frame.hpp"
#include "KomaRaw.hpp"

// ---- RAW helper process: raw/main.cpp in koma-raw.exe -------------------------------------
static std::wstring programFolder() { wchar_t p[32768]; GetModuleFileNameW(nullptr, p, 32768); std::wstring s = p; return s.substr(0, s.rfind(L'\\')); }
static int koma_raw(id path, uint32_t edge, float** rgba, uint32_t* width, uint32_t* height) {
    static dispatch_semaphore_t slot = dispatch_semaphore_create(std::clamp<long>(long(std::thread::hardware_concurrency() / 2), 2, 4));
    dispatch_semaphore_wait(slot, DISPATCH_TIME_FOREVER);
    struct Leave { ~Leave() { dispatch_semaphore_signal(slot); } } leave;
    struct Handle { HANDLE h = nullptr; ~Handle() { if (h) CloseHandle(h); } } in, out, job, process, thread;
    SECURITY_ATTRIBUTES share{sizeof share, nullptr, TRUE};
    if (!CreatePipe(&in.h, &out.h, &share, 1 << 20)) return -1;
    SetHandleInformation(in.h, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOEXW s{}; s.StartupInfo.cb = sizeof s; s.StartupInfo.dwFlags = STARTF_USESTDHANDLES; s.StartupInfo.hStdOutput = out.h;
    SIZE_T bytes = 0; InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes); std::vector<char> list(bytes); s.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(list.data());
    InitializeProcThreadAttributeList(s.lpAttributeList, 1, 0, &bytes); UpdateProcThreadAttribute(s.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &out.h, sizeof(HANDLE), nullptr, nullptr);
    const std::wstring exe = programFolder() + L"\\koma-raw.exe"; std::wstring line = L"\"" + exe + L"\" \"" + wide(path->str) + L"\" " + std::to_wstring(edge);
    PROCESS_INFORMATION p{};
    const BOOL started = CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &s.StartupInfo, &p);
    DeleteProcThreadAttributeList(s.lpAttributeList); CloseHandle(out.h); out.h = nullptr;
    if (!started) return -1;
    process.h = p.hProcess; thread.h = p.hThread; job.h = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{}; limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limit, sizeof limit); AssignProcessToJobObject(job.h, p.hProcess); ResumeThread(p.hThread);
    std::thread guard([h = p.hProcess] { if (WaitForSingleObject(h, 120000) == WAIT_TIMEOUT) TerminateProcess(h, 9); });
    auto exact = [&](void* to, size_t n) { auto* q = static_cast<char*>(to); while (n) { DWORD got = 0; if (!ReadFile(in.h, q, DWORD(std::min<size_t>(n, 1 << 20)), &got, nullptr) || !got) return false; q += got; n -= got; } return true; };
    uint32_t head[3]{};
    bool ok = exact(head, sizeof head) && head[0] == 0x35574152 && head[1] && head[2] && size_t(head[1]) * head[2] <= 150000000 && (!edge || std::max(head[1], head[2]) <= edge);
    float* pixels = ok ? static_cast<float*>(malloc(size_t(head[1]) * head[2] * 16)) : nullptr;
    ok = pixels && exact(pixels, size_t(head[1]) * head[2] * 16);
    if (!ok) TerminateProcess(p.hProcess, 9);
    guard.join(); DWORD code = 1; GetExitCodeProcess(p.hProcess, &code);
    if (!ok || code) { free(pixels); return -2; }
    *rgba = pixels; *width = head[1]; *height = head[2]; return 0;
}

// ---- What the translated headers expect around them ------------------------------------------
#define M_PI std::numbers::pi
template<class T> static inline simd_float4 read(const T* p) { return {float(p[0]), float(p[1]), float(p[2]), float(p[3])}; }
template<class T> static inline void write(T* p, simd_float4 v) {
    if constexpr (std::is_same_v<T, float>) { v = simd_clamp(v, 0.f, 1.f); memcpy(p, v.v, sizeof v.v); }
    else for (int i = 0; i < 4; ++i) p[i] = T(std::clamp(v.v[i], 0.f, float(std::numeric_limits<T>::max())) + .5f);
}
#include "KomaPhoto.hpp"
#include "KomaRaster.hpp"
// Selections are base64 of a size and a zlib stream.
static id pack_selection(const uint8_t* pixels, uint32_t w, uint32_t h) {
    const char size[] = {char(w >> 8), char(w), char(h >> 8), char(h)};
    return make_data(std::string(size, 4) + zlib_deflate(pixels, size_t(w) * h))->base64EncodedStringWithOptions(0);
}
static id base64(const std::string& s) { DWORD n = 0; std::string out; CryptStringToBinaryA(s.data(), DWORD(s.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT, nullptr, &n, nullptr, nullptr); out.resize(n); return n && CryptStringToBinaryA(s.data(), DWORD(s.size()), CRYPT_STRING_BASE64, reinterpret_cast<BYTE*>(out.data()), &n, nullptr, nullptr) ? make_data(out) : id(); }
static KomaRaster unpack_selection(id value) {
    if (!value->isKindOfClass(cls_NSString) || value->str.size() < 12 || value->str.size() > 6000000) return {};
    static std::mutex mu; static std::list<std::pair<std::string, id>> cache; std::lock_guard lock(mu);
    for (auto i = cache.begin(); i != cache.end(); ++i) if (i->first == value->str) { cache.splice(cache.begin(), cache, i); break; }
    if (cache.empty() || cache.front().first != value->str) {
        id data = base64(value->str); if (data->str.size() < 5) return {};
        auto* s = reinterpret_cast<const uint8_t*>(data->str.data()); const uint32_t w = s[0] * 256 + s[1], h = s[2] * 256 + s[3];
        if (!w || !h || w > 2048 || h > 2048) return {};
        std::string raw(4 + size_t(w) * h, 0); memcpy(raw.data(), s, 4);
        if (!zlib_inflate(s + 4, data->str.size() - 4, reinterpret_cast<uint8_t*>(raw.data()) + 4, size_t(w) * h)) return {};
        cache.emplace_front(value->str, make_data(std::move(raw))); while (cache.size() > 24) cache.pop_back();
    }
    id b = cache.front().second; auto* p = static_cast<const uint8_t*>(b->bytes());
    return {uint32_t(p[0] * 256 + p[1]), uint32_t(p[2] * 256 + p[3]), b};
}
#include "KomaMasks.hpp"
#include "KomaCatalog.hpp"
#include "KomaPresets.hpp"
#include "KomaExport.hpp"
#include "KomaOutput.hpp"

// The folder chosen for an export, held by identity so another drive or folder at the same path is not used instead.
struct ExportDestination {
    int error = 0; size_t width = 0, height = 0, bitsPerChannel = 0; BY_HANDLE_FILE_INFORMATION identity{};
    static int code(DWORD e) {
        switch (e) {
            case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: case ERROR_DISK_QUOTA_EXCEEDED: return ENOSPC;
            case ERROR_ACCESS_DENIED: case ERROR_WRITE_PROTECT: case ERROR_SHARING_VIOLATION: return EACCES;
            case ERROR_NOT_ENOUGH_MEMORY: case ERROR_OUTOFMEMORY: return ENOMEM;
            case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_NOT_READY: case ERROR_DEV_NOT_EXIST: case ERROR_BAD_NETPATH: case ERROR_NETNAME_DELETED: case ERROR_INVALID_DRIVE: return ESTALE;
        }
        return EIO;
    }
    static HANDLE open(const id& dir, DWORD share) { return CreateFileW(wide(dir->str).c_str(), FILE_LIST_DIRECTORY, share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr); }
    explicit ExportDestination(id dir) { HANDLE h = open(dir, 7); if (h == INVALID_HANDLE_VALUE) { error = code(GetLastError()); return; } if (!GetFileInformationByHandle(h, &identity)) error = code(GetLastError()); CloseHandle(h); if (!error && !(identity.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) error = ENOTDIR; }
    bool matches(HANDLE h) const { BY_HANDLE_FILE_INFORMATION n{}; return GetFileInformationByHandle(h, &n) && n.dwVolumeSerialNumber == identity.dwVolumeSerialNumber && n.nFileIndexHigh == identity.nFileIndexHigh && n.nFileIndexLow == identity.nFileIndexLow && !CompareFileTime(&n.ftCreationTime, &identity.ftCreationTime); }
    bool available(id dir) { if (error) return false; HANDLE h = open(dir, 7); if (h == INVALID_HANDLE_VALUE) error = code(GetLastError()); else { if (!matches(h)) error = ESTALE; CloseHandle(h); } return !error; }
    id message() const {
        if (error == ENOTSUP) return S("这台电脑没有可用的 HEVC 编码器，无法写 HEIC。请从 Microsoft Store 安装“HEVC 视频扩展”，或改用 JPG / TIFF");
        if (error == EFBIG) return S("输出尺寸过大，请减小尺寸后重试");
        if (error == ENOMEM) return S("可用内存不足，请释放内存后重试");
        if (error == ENOSPC) return S("目标磁盘空间不足");
        if (error == EACCES || error == EPERM || error == EROFS) return S("目标文件夹不可写");
        if (error == ESTALE || error == ENOENT || error == ENXIO || error == ENOTDIR) return S("目标磁盘已断开或文件夹已更换");
        return error ? S("无法写入或同步目标文件") : S("原片变化、解码或渲染失败");
    }
};
namespace KomaOutput {
static CFStringRef cgColorSpaceName(CFColorSpace cs) { return cs == CF_COLOR_SPACE_DISPLAY_P3 ? kCGColorSpaceDisplayP3 : cs == CF_COLOR_SPACE_ADOBE_RGB ? kCGColorSpaceAdobeRGB1998 : cs == CF_COLOR_SPACE_PROPHOTO_RGB ? kCGColorSpaceROMMRGB : kCGColorSpaceSRGB; }
static CGImageRef convert(CGImageRef image, id settings, bool, int& error, CGSize lockedCrop) {
    const double w = double(image->w), h = double(image->h); const bool useCrop = round(lockedCrop.width) == w && round(lockedCrop.height) == h;
    const CGSize target = useCrop ? size(lockedCrop.width, lockedCrop.height, settings) : size(w, h, settings);
    const ColorName space = cgColorSpaceName(engineColorSpace(settings[S("colorSpace")]));
    if (target.width == w && target.height == h && space == image->space) return CGImageRetain(image);
    if (exceedsLimit(target)) { error = EFBIG; return nullptr; }
    CGImageRef out = nullptr;
    try { out = convert_image(image, size_t(target.width), size_t(target.height), space); } catch (const std::bad_alloc&) {}
    if (!out) error = ENOMEM;
    return out;
}
bool describe(CGSize extent, const id& settings, std::string& text) {
    const CGSize t = size(extent.width, extent.height, settings); id more = settings->mutableCopy(); more->set(S("allowUpscale"), num(true)); const CGSize asked = size(extent.width, extent.height, more);
    const bool same = t.width == round(extent.width) && t.height == round(extent.height), ok = !exceedsLimit(t) || (same && settings[S("colorSpace")]->isEqual(S("sRGB")));
    const bool en = NSUserDefaults::standardUserDefaults()->stringForKey(S("koma.lang"))->isEqual(S("en"));
    text = !ok ? (en ? "The output is too large. Reduce the size." : "输出过大，请降低像素值或缩放比例。")
        : format(en ? "About %.0f × %.0f px  ·  %s" : "预计 %.0f × %.0f px  ·  %s", {t.width, t.height, CGSizeEqualToSize(asked, t) ? (en ? "in proportion" : "按成片画幅等比输出") : (en ? "upscaling is off, original size kept" : "未允许放大，保留原尺寸")});
    return ok;
}
}

static id encode_float_srgb_to_jpeg(const float* rgba, uint32_t w, uint32_t h, float quality, CFStringRef space) {
    std::vector<uint8_t> px(size_t(w) * h * 4);
    for (size_t i = 0; i < px.size(); ++i) px[i] = uint8_t(std::lround(std::clamp(rgba[i], 0.f, 1.f) * 255));
    return encode_rgba8_jpeg(px.data(), w, h, quality, space);
}
static CGImageRef create_cgimage_from_srgb_float(const float* rgba, uint32_t w, uint32_t h, bool, CFStringRef space = kCGColorSpaceSRGB) {
    auto* px = static_cast<uint8_t*>(malloc(size_t(w) * h * 4)); if (!px) return nullptr;
    for (size_t i = 0; i < size_t(w) * h * 4; ++i) px[i] = uint8_t(std::lround(std::clamp(rgba[i], 0.f, 1.f) * 255));
    return new CGImage{w, h, 8, space, std::shared_ptr<void>(px, free)};
}
static id encode_cgimage_to_jpeg(CGImageRef m, float q) {
    if (m->bits != 8) return encode_image(m, "jpg", q, std::string());
    return encode_rgba8_jpeg(static_cast<const uint8_t*>(m->pixels.get()), uint32_t(m->w), uint32_t(m->h), q, m->space); }
#include "KomaImageCodec.hpp"
static int raw_preview(id path, id cache, bool readOnly, float** pixels, uint32_t* width, uint32_t* height) {
    id attrs = NSFileManager::defaultManager()->attributesOfItemAtPath(path);
    if (!attrs) return -1;
    struct Header { uint64_t size; double modified; uint32_t w, h; } info{attrs->fileSize(), attrs->fileModificationDate()->timeIntervalSince1970(), 0, 0};
    if (readOnly) {
        id file = NSData::dataWithContentsOfFile(cache); Header saved{};
        if (file->str.size() < sizeof saved) return -1;
        memcpy(&saved, file->bytes(), sizeof saved); const size_t bytes = size_t(saved.w) * saved.h * 16;
        if (saved.size != info.size || saved.modified != info.modified || !saved.w || !saved.h || saved.w > 1600 || saved.h > 1600 || file->str.size() != sizeof saved + bytes) return -1;
        auto* buf = static_cast<float*>(malloc(bytes)); if (!buf) return -1;
        memcpy(buf, file->str.data() + sizeof saved, bytes); *pixels = buf; *width = saved.w; *height = saved.h; return 0;
    }
    if (koma_raw(path, 1600, pixels, width, height)) return -1;
    if (cache->length()) {
        info.w = *width; info.h = *height; NSFileManager::defaultManager()->createDirectoryAtPath_withIntermediateDirectories_attributes(cache->stringByDeletingLastPathComponent(), true, nullptr);
        id d = NSMutableData::data(); d->appendBytes_length(&info, sizeof info); d->appendBytes_length(*pixels, size_t(info.w) * info.h * 16); d->writeToFile_atomically(cache, true);
    }
    return 0;
}

// Encode beside the target, flush, then take a free name. An existing file is never replaced.
static bool save_cgimage_to_url(CGImageRef cg, id url, id format, id* saved, ExportDestination* out, double quality = .95, id source = nullptr, bool keepMetadata = true, bool stripGPS = true, bool gainMap = false) {
    if (!cg || !url || out->error) return false;
    id dir = url->URLByDeletingLastPathComponent(); HANDLE hold = ExportDestination::open(dir, FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (hold == INVALID_HANDLE_VALUE) { out->error = ExportDestination::code(GetLastError()); return false; }
    struct Close { HANDLE h; ~Close() { CloseHandle(h); } } close{hold};
    if (!out->matches(hold)) { out->error = ESTALE; return false; }
    id data; int bits = cg->bits;
    try { data = encode_image(cg, format->str, quality, keepMetadata && source ? export_exif(source->str, cg->w, cg->h, stripGPS) : std::string(), gainMap, &bits); } catch (const std::bad_alloc&) { out->error = ENOMEM; return false; }
    if (!data) { out->error = format->str == "heic" ? ENOTSUP : EIO; return false; }
    const std::wstring temp = wide(dir->str + "\\.koma-" + NSUUID::UUID()->str);
    HANDLE f = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { out->error = ExportDestination::code(GetLastError()); return false; }
    BOOL ok = TRUE; for (size_t at = 0; ok && at < data->str.size();) { DWORD n = 0; ok = WriteFile(f, data->str.data() + at, DWORD(std::min<size_t>(data->str.size() - at, 1 << 26)), &n, nullptr) && n; at += n; }
    ok = ok && FlushFileBuffers(f); if (!ok) out->error = ExportDestination::code(GetLastError()); CloseHandle(f);
    id stem = export_stem(url->lastPathComponent()); const std::string ext = url->pathExtension()->str;
    for (int n = 1; ok && n <= 10000; ++n) {
        id target = dir->URLByAppendingPathComponent(S(stem->str + (n > 1 ? " (" + std::to_string(n) + ")" : "") + "." + ext));
        if (MoveFileExW(temp.c_str(), wide(target->str).c_str(), MOVEFILE_WRITE_THROUGH)) { if (saved) *saved = target; out->width = cg->w; out->height = cg->h; out->bitsPerChannel = size_t(bits); return true; }
        const DWORD e = GetLastError();
        if (e != ERROR_ALREADY_EXISTS && e != ERROR_FILE_EXISTS && !(e == ERROR_ACCESS_DENIED && NSFileManager::defaultManager()->fileExistsAtPath(target))) { out->error = ExportDestination::code(e); break; }
    }
    if (!out->error) out->error = EEXIST;
    DeleteFileW(temp.c_str()); return false;
}
static id safe_file_name(id name) {
    std::wstring w = wide(name->str); std::string out; bool last = false; std::wstring s;
    for (wchar_t c : w) { const bool bad = c < 32 || iswspace(c) || wcschr(L"/\\:*?\"<>|", c); s += bad ? L'_' : c; }
    (void)last; while (!s.empty() && s.back() == L'.') s.pop_back(); return S(utf8(s));
}

#include "ai_models.hpp"
#include "KomaReferenceMatch.hpp"
#include "KomaAutoGrade.hpp"
#include "KomaSelection.hpp"
#include "KomaBurstCluster.hpp"
#include "KomaVisualProof.hpp"
#include "KomaAgentProtocol.hpp"
#include "editor_ipc.hpp"

// Photo folders of other catalogs: the drives of this PC, and the part of a path after its drive or volume name (nil without one).
static id NSTemporaryDirectory() { wchar_t p[MAX_PATH + 1]; GetTempPathW(MAX_PATH + 1, p); return S(utf8(p)); }
static id drive_roots() { id a = arr({}); const DWORD all = GetLogicalDrives(); for (int i = 0; i < 26; ++i) if (all >> i & 1) a->addObject(S(std::string(1, char('A' + i)) + ":\\")); return a; }
static id volume_tail(id path) {
    std::string s = path->str; for (char& c : s) if (c == '\\') c = '/';
    size_t at = std::string::npos; if (s.size() >= 3 && isalpha(uint8_t(s[0])) && s[1] == ':' && s[2] == '/') at = 3; else if (s.starts_with("/Volumes/")) { at = s.find('/', 9); if (at != std::string::npos) ++at; }
    if (at == std::string::npos) return nullptr;
    while (s.size() > at && s.back() == '/') s.pop_back(); return S(s.substr(at));
}
#include "KomaExternalCatalog.hpp"

// ---- Library ------------------------------------------------------------------------------------
struct CFLibraryStore {
    sqlite3* _db = nullptr; std::mutex _mu; id _dbPath, _thumbDir, _latestBatchId;
    static CFLibraryStore* open(id base, id cache);
#include "CFLibraryStore.CFLibraryStore.decl"
    void extractHeaderMetaForPath_width_height_capturedAt_camera(id path, int* w, int* h, id* date, id* cam);
    void saveGradedThumbnailFromJPEG_forPhotoId(id jpeg, id pid);
    id thumbnailDataForPhotoId_preferOriginal(id pid, bool original);
};
static id cf_sha256_id(id text) {
    BYTE h[32]; char hex[17]; const std::string s = text->str;
    BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(s.data())), ULONG(s.size()), h, 32);
    for (int i = 0; i < 8; ++i) snprintf(hex + i * 2, 3, "%02x", h[i]);
    return S(hex);
}
#include "CFLibraryStore.cpp.inc"
void CFLibraryStore::extractHeaderMetaForPath_width_height_capturedAt_camera(id path, int* w, int* h, id* date, id* cam) {
    const Exif e = read_exif(path->str); *w = e.width; *h = e.height; if (e.orientation() >= 5) std::swap(*w, *h);
    *date = S(e.captured()); *cam = S(e.text(false, 0x110));
    if (!(*date)->length()) if (id m = NSFileManager::defaultManager()->attributesOfItemAtPath(path)[NSFileModificationDate]) { NSDateFormatter f; f.dateFormat = S("yyyy:MM:dd HH:mm:ss"); *date = f.stringFromDate(m); }
}
void CFLibraryStore::saveGradedThumbnailFromJPEG_forPhotoId(id jpeg, id pid) {
    if (!jpeg->length() || !pid->length()) return;
    if (id t = shrink_jpeg(jpeg, 360)) t->writeToFile_atomically(_thumbDir->stringByAppendingPathComponent(S(pid->str + "_graded.jpg")), true);
}
id CFLibraryStore::thumbnailDataForPhotoId_preferOriginal(id pid, bool original) {
    if (!pid->length()) return nullptr;
    id graded = _thumbDir->stringByAppendingPathComponent(S(pid->str + "_graded.jpg")), orig = _thumbDir->stringByAppendingPathComponent(S(pid->str + "_orig.jpg"));
    if (!original) if (id d = NSData::dataWithContentsOfFile(graded); d->length()) return d;
    if (id d = NSData::dataWithContentsOfFile(orig); d->length()) return d;
    id row = photoById(pid), path = row[S("path")];
    if (!path->length() || !NSFileManager::defaultManager()->fileExistsAtPath(path)) return nullptr;
    id jpg = thumbnail_jpeg(path->str, 360);
    float* px = nullptr; uint32_t w = 0, h = 0;
    if (!jpg && row[S("isRaw")]->boolValue() && !koma_raw(path, 360, &px, &w, &h)) {
        for (size_t i = 0; i < size_t(w) * h * 4; ++i) { const float x = std::clamp(px[i], 0.f, 1.f); px[i] = x <= .0031308f ? 12.92f * x : 1.055f * powf(x, 1 / 2.4f) - .055f; }
        jpg = encode_float_srgb_to_jpeg(px, w, h, .82f, kCGColorSpaceSRGB); free(px);
    }
    if (jpg) jpg->writeToFile_atomically(orig, true);
    return jpg;
}

namespace KomaAgent {
#define near near_
// Names that Windows keeps for devices, or changes on writing, would not name the file the client asked for.
static bool filename(id name) {
    const std::string& s = name->str; if (!name->length() || s[0] == '.' || s.back() == '.' || s.back() == ' ' || s.size() > 255) return false;
    for (unsigned char c : s) if (c < 32 || c == 127 || strchr("/\\:*?\"<>|", c)) return false;
    static const std::set<std::string> devices{"con", "prn", "aux", "nul", "conin$", "conout$"}; const std::string stem = S(s.substr(0, s.find('.')))->lowercaseString()->str;
    return !devices.count(stem) && !(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && isdigit(uint8_t(stem[3])));
}
static bool photo(id folder, id name) {
    if (!filename(name) || !cf_supported_extensions()->containsObject(name->pathExtension()->lowercaseString())) return false;
    WIN32_FIND_DATAW f; HANDLE h = FindFirstFileW(wide(folder->stringByAppendingPathComponent(name)->str).c_str(), &f); if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h); const bool link = (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && (f.dwReserved0 == IO_REPARSE_TAG_SYMLINK || f.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT);
    return !(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !link;
}
#undef near
}
namespace KomaAgent { static id maskFields(); }
#include "KomaAgent.hpp"
#include "KomaAgentMasks.hpp"

// ---- Controller -----------------------------------------------------------------------------------
enum { NSControlStateValueOff, NSControlStateValueOn, NSControlStateValueMixed };
static struct { int pageWorld = 0; } WKContentWorld;
struct WKUserContentController {}; struct WKScriptMessage { id value; id body() const { return value; } };
struct ChromaFilmAppDelegate;
static ChromaFilmAppDelegate* activeController;
#include "ChromaFilmTypes.hpp"
struct ChromaFilmAppDelegate {
    CFEngineRef _engine = nullptr;
    dispatch_queue_t _gpuQueue = dispatch_queue_create("gpu", DISPATCH_QUEUE_SERIAL), _decodeQueue = dispatch_queue_create("decode", DISPATCH_QUEUE_CONCURRENT),
        _libQueue = dispatch_queue_create("library", DISPATCH_QUEUE_SERIAL), _thumbQueue = dispatch_queue_create("thumbs", DISPATCH_QUEUE_CONCURRENT), _selectionQueue = dispatch_queue_create("selection", DISPATCH_QUEUE_SERIAL);
    dispatch_source_t editorListener; id editorSession; struct { int state = 0; } editorMenu;
    std::atomic<uint64_t> _selectionTicket{0}; std::atomic<unsigned long> _pressure{0};
    dispatch_semaphore_t _decodeSem = dispatch_semaphore_create(std::clamp<long>(long(std::thread::hardware_concurrency() / 2), 2, 4));
    std::shared_ptr<DecodedPreviewEntry> _activePreview; uint32_t _prevW = 0, _prevH = 0; int _isRaw = 0, _renderVersion = CF_RENDER_VERSION; bool _jpegDisabled = false;
    std::atomic<int> _softProofAtomic{CF_SOFT_PROOF_NONE}; std::atomic<bool> _directForImport{false};
    std::string _canvasComparePhotoId, _canvasCompareGeomKey, _canvasDisplayPhotoId; bool _snapshotMode = false, _metalCanvasEligible = false, _metalCanvasVisibleJS = false; NSRect _metalCanvasRect;
    std::string _loadedRecipeId, _gpuNegativePhotoId, _gpuDarkroomPhotoId, _activeRecipeId = "portra400_documentary";
    KomaDevelopOptions _lastDevOpt{}; CFDarkroomOptions _lastDarkOpt{}; KomaGradeOptions _lastGrading{}; CFFilmFrameOptions _lastFrameOpt;
    id _currentCapturedAt = S(""), _currentMetadata, _currentSourceMetadata; CGSize _currentSourceSize;
    std::mutex _cacheMutex; std::list<std::shared_ptr<DecodedPreviewEntry>> _previewLRU; std::list<RenderedFrameEntry> _frameLRU;
    std::unordered_map<std::string, std::shared_future<std::shared_ptr<DecodedPreviewEntry>>> _inflightDecodes;
    std::mutex _imgMutex; id _origJpeg, _frameJpeg, _variantCompareJpeg; bool _variantCompareActive = false; uint64_t _originalVersion = 0;
    std::atomic<uint64_t> _frameSeq{0}, _latestLoadTicket{0}, _latestDevTicket{0}, _latestDarkTicket{0}, _latestGradeTicket{0}, _latestFrameTicket{0};
    bool _singleActive = false, _switching = false, _migrating = false, _backingUp = false, _batchActive = false; std::atomic<bool> _saveFailed{false}, _batchCancelRequested{false}; id _pendingWrites = dict({});

    HWND window = nullptr; WebViewRef webView; MetalCanvas* metalCanvas = nullptr; CFLibraryStore* library = nullptr;
    id catalogRoot, catalogKey, resourceRoot, webRoot, cacheRoot, cachesBase, currentPhotoId, currentPhotoPath, pendingOpenURLs, pendingSnapshotCommand, lastLibraryFilter = dict({{S("scope"), S("all")}, {S("sortBy"), S("imported")}});

    ChromaFilmAppDelegate() { _lastDevOpt.format_width_mm = 36; _lastDevOpt.crop_fraction = 1; _lastDevOpt.enable_grain = 1; _lastDevOpt.seed = 202; cf_grading_init_default(&_lastGrading); }
#include "ChromaFilmAppDelegate.ChromaFilmApp.decl"
#include "ChromaFilmAppDelegate.KomaRenderPipeline.decl"
#include "ChromaFilmAppDelegate.KomaCatalogSession.decl"
#include "ChromaFilmAppDelegate.KomaWebBridge.decl"
#include "ChromaFilmAppDelegate.KomaExportService.decl"
#include "ChromaFilmAppDelegate.KomaAgentSession.decl"
    void applyMetalCanvasPresentation(); void buildMainMenu() {} void menuAgentConfig(id);
    void resolvePaths(); void initializeEngine_capacity(char* err, size_t cap); void reopenCatalog(id key); bool openCatalog(bool switching); void attach(); int start(); void terminate(); void quit();
    void serve(const WebRequest& r); void windowsMenu(int item); void about();
};
#include "ChromaFilmApp.cpp.inc"
#include "KomaRenderPipeline.cpp.inc"
#include "KomaCatalogSession.cpp.inc"
#include "KomaWebBridge.cpp.inc"
#include "KomaExportService.cpp.inc"
#include "KomaAgentSession.cpp.inc"

void ChromaFilmAppDelegate::applyMetalCanvasPresentation() {
    if (!metalCanvas) return;
    const bool show = !_snapshotMode && _metalCanvasEligible && _metalCanvasRect.size.width > 16 && _metalCanvasRect.size.height > 16 && metalCanvas->hasImage() && currentPhotoId->length() && _canvasDisplayPhotoId == currentPhotoId->str;
    metalCanvas->present(show ? &_metalCanvasRect : nullptr);
    if (_metalCanvasVisibleJS != show) { _metalCanvasVisibleJS = show; callJS_withDict(S("onMetalCanvasState"), dict({{S("active"), num(show)}})); }
}
void ChromaFilmAppDelegate::resolvePaths() { resourceRoot = S(utf8(programFolder())); webRoot = resourceRoot->stringByAppendingPathComponent(S("web")); }
void ChromaFilmAppDelegate::initializeEngine_capacity(char* err, size_t cap) {
    std::string shaders = resourceRoot->str + "\\shaders"; if (const char* a = getenv("KOMA_ADAPTER"); a && *a) shaders += std::string("|") + a;
    _engine = cf_engine_create(shaders.c_str(), (resourceRoot->str + "\\recipes\\v1").c_str(), err, cap);
}

static std::string known_folder(REFKNOWNFOLDERID which) { PWSTR p = nullptr; std::string s; if (SUCCEEDED(SHGetKnownFolderPath(which, 0, nullptr, &p))) s = utf8(p); CoTaskMemFree(p); return s; }
CFLibraryStore* CFLibraryStore::open(id base, id cache) {
    auto* s = new CFLibraryStore; if (s->start_catalog(base, cache)) return s;
    s->close(); delete s; return nullptr;
}
bool ChromaFilmAppDelegate::openCatalog(bool switching) {
    resolvePaths(); auto* fm = NSFileManager::defaultManager();
    if (const char* over = getenv("CHROMAFILM_LIBRARY_DIR"); over && *over) { catalogRoot = S(over)->stringByStandardizingPath(); cachesBase = catalogRoot->stringByAppendingPathComponent(S("cache")); }
    else if (fm->fileExistsAtPath(S(utf8(programFolder()) + "\\portable.txt"))) { catalogRoot = S(utf8(programFolder()) + "\\data"); cachesBase = catalogRoot->stringByAppendingPathComponent(S("cache")); }
    else { catalogRoot = S(known_folder(FOLDERID_RoamingAppData) + "\\Koma"); cachesBase = S(known_folder(FOLDERID_LocalAppData) + "\\Koma\\Cache"); }
    NSUserDefaults::standardUserDefaults()->file = catalogRoot->stringByAppendingPathComponent(S("settings.json"));
    id marker = catalogRoot->stringByAppendingPathComponent(S("current.txt")), last = NSString::stringWithContentsOfFile_encoding(marker, 4);
    if (!catalogKey) catalogKey = is_uuid(last) ? last : S("main");
    // Only a first launch may create a blank catalog. A vanished database is a recovery event.
    bool first = !switching && !last->length() && !fm->fileExistsAtPath(catalogRoot->stringByAppendingPathComponent(S("Backups")));
    for (;;) {
        id base = catalogPath(catalogKey); cacheRoot = cachesBase->stringByAppendingPathComponent(catalogKey);
        if (first || fm->fileExistsAtPath(base->stringByAppendingPathComponent(S("library.sqlite")))) library = CFLibraryStore::open(base, cacheRoot);
        if (library) break;
        first = false; NSAlert a; a.messageText = S("无法打开图库"); a.informativeText = S("请检查数据库、目录权限及剩余磁盘空间。可以用备份创建独立图库。");
        if (switching) { a.runModal(); return false; }
        a.addButtonWithTitle(S("从备份恢复…")); a.addButtonWithTitle(S("退出")); if (!catalogKey->isEqual(S("main"))) a.addButtonWithTitle(S("返回主图库"));
        const int r = a.runModal(); if (r == NSAlertFirstButtonReturn) { recoverAtStartup(); continue; } if (r == NSAlertThirdButtonReturn) { catalogKey = S("main"); continue; }
        return false;
    }
    char err[512]{}; initializeEngine_capacity(err, sizeof err);
    if (!_engine) { koma_message(S("DirectX 12 引擎初始化失败"), S(err)); return false; }
    if (!catalogKey->writeToFile_atomically(marker, true)) dispatch_async(dispatch_get_main_queue(), [this] { libraryError(S("图库已打开，但无法记住本次选择。请检查可用空间，下次启动时核对图库名称。")); });
    return true;
}
void ChromaFilmAppDelegate::attach() {
    activeController = this; window = shell.window; webView.p = &shell.web; metalCanvas = shell.canvas.core ? &shell.canvas : nullptr; shell.setTitle(catalogTitle(catalogKey));
}
void ChromaFilmAppDelegate::reopenCatalog(id key) {
    auto* next = new ChromaFilmAppDelegate; next->catalogKey = key;
    if (!next->openCatalog(true)) return;     // this catalog stays open; the failed controller owns no window
    if (metalCanvas) metalCanvas->present(nullptr);
    // Keep the pipe open while the catalog changes. Calls still running here lose their session first.
    if (editorListener && next->editorControlGranted()) { next->editorListener = editorListener; next->editorSession = editorSession; next->editorMenu.state = NSControlStateValueOn; editorSession = nullptr; editorListener = nullptr; }
    else setEditorControl(false);
    ++_latestLoadTicket; webView.p = nullptr; window = nullptr; metalCanvas = nullptr; next->attach(); shell.load();
    // Work already queued may still point here, so the old controller itself is kept.
    dispatch_async(_gpuQueue, [this] { cf_engine_destroy(_engine); _engine = nullptr; });
    dispatch_async(_libQueue, [this] { library->close(); });
}

static id query_value(const std::string& q, const std::string& key) {
    for (size_t at = 0; at <= q.size();) {
        const size_t e = std::min(q.find('&', at), q.size()); const std::string item = q.substr(at, e - at); at = e + 1;
        if (!item.starts_with(key + "=")) continue;
        std::string v; for (size_t i = key.size() + 1; i < item.size(); ++i) if (item[i] == '%' && i + 2 < item.size()) { v += char(strtol(item.substr(i + 1, 2).c_str(), nullptr, 16)); i += 2; } else v += item[i] == '+' ? ' ' : item[i];
        return S(v);
    }
    return nullptr;
}
void ChromaFilmAppDelegate::serve(const WebRequest& r) {
    if (r.path == "__thumb") {
        id pid = query_value(r.query, "id"); const bool original = query_value(r.query, "orig")->boolValue(); auto reply = r.reply;
        dispatch_async(_thumbQueue, [=, this] { reply(library->thumbnailDataForPhotoId_preferOriginal(pid, original), "image/jpeg"); }); return;
    }
    if (r.path == "__frame" || r.path == "__original" || r.path == "__variant_compare") {
        std::lock_guard l(_imgMutex); r.reply(r.path == "__frame" ? _frameJpeg : r.path == "__original" ? _origJpeg : elvis(_variantCompareJpeg, _origJpeg), "image/jpeg"); return;
    }
    if (r.path == "__manifest") { r.reply(NSData::dataWithContentsOfFile(resourceRoot->stringByAppendingPathComponent(S("recipes/v1/manifest.json"))), "application/json; charset=utf-8"); return; }
    const std::string rel = r.path.empty() ? "index.html" : r.path;
    if (rel.find("..") != rel.npos || rel.find_first_of(":\\%\x01") != rel.npos) { r.reply(nullptr, nullptr); return; }
    id data = NSData::dataWithContentsOfFile(webRoot->stringByAppendingPathComponent(S(rel))); id s = S(rel);
    r.reply(data, s->hasSuffix(S(".html")) ? "text/html; charset=utf-8" : s->hasSuffix(S(".css")) ? "text/css; charset=utf-8" : s->hasSuffix(S(".js")) ? "application/javascript; charset=utf-8" : "application/octet-stream");
}

void ChromaFilmAppDelegate::about() {
    NSAlert a; a.messageText = S(std::string("Koma ") + kKomaVersion);
    a.informativeText = S("Koma 原作者 Filtain 及贡献者，Apache-2.0。Windows 移植版。\n图形引擎：" + std::string(cf_engine_gpu_name(_engine)) + "\nRAW 解码：LibRaw（LGPL-2.1，动态库可替换）。\n许可证全文在程序目录的 licenses 文件夹。"); a.runModal();
}
void ChromaFilmAppDelegate::windowsMenu(int item) {
    const bool en = activeLanguage()->isEqualToString(S("en")); std::vector<std::pair<int, id>> m; auto add = [&](int n, const char* zh, const char* e) { m.push_back({n, S(en ? e : zh)}); };
    add(1, "批量导入照片…\tCtrl+I", "Import Photos…\tCtrl+I"); add(2, "导入文件夹…", "Import a Folder…"); add(3, "导出当前成片…\tCtrl+E", "Export Current Photo…\tCtrl+E"); add(4, "刷新原片状态\tCtrl+R", "Refresh File Status\tCtrl+R"); add(0, "", "");
    add(5, "切换图库…", "Switch Catalog…"); add(6, "从旧图库创建副本…", "Import Legacy Catalog…"); add(7, "立即备份图库记录", "Back Up Catalog Now"); add(8, "从备份恢复图库…", "Restore Catalog from Backup…"); add(9, "导入旧版预设…", "Import Legacy Presets…"); add(0, "", "");
    add(10, "撤销\tCtrl+Z", "Undo\tCtrl+Z"); add(11, "重做\tCtrl+Shift+Z", "Redo\tCtrl+Shift+Z"); add(12, "图库目录\tCtrl+L", "Library Sidebar\tCtrl+L"); add(13, "图库网格\tCtrl+G", "Library Grid\tCtrl+G"); add(0, "", "");
    add(editorListener ? -18 : 18, "允许 Agent 控制编辑窗口", "Allow Agent to Control Editor Window"); add(19, "复制 Agent 配置（MCP）…", "Copy Agent Configuration (MCP)…"); add(0, "", "");
    add(en ? 14 : -14, "简体中文", "简体中文"); add(en ? -15 : 15, "English", "English"); add(0, "", ""); add(16, "关于 Koma", "About Koma"); add(17, "退出", "Quit");
    switch (item ? item : shell.popup(m)) {
        case 1: presentImportDialog(); break;
        case 2: { auto* p = NSOpenPanel::openPanel(); p->canChooseFiles = false; p->canChooseDirectories = p->allowsMultipleSelection = true; p->title = S(en ? "Import folders" : "导入文件夹"); if (p->runModal() == NSModalResponseOK) importURLsAndRefresh_openFirst(p->URLs, true); break; }
        case 3: menuExportFile(nullptr); break; case 4: refreshCatalog(nullptr); break; case 5: menuCatalogs(nullptr); break; case 6: menuMigrate(nullptr); break; case 7: menuBackup(nullptr); break;
        case 8: menuRestore(nullptr); break; case 9: menuImportPresets(nullptr); break; case 10: menuUndoEdit(nullptr); break; case 11: menuRedoEdit(nullptr); break; case 12: menuToggleLibrary(nullptr); break;
        case 13: menuToggleGrid(nullptr); break; case 14: menuSetLanguageZh(nullptr); break; case 15: menuSetLanguageEn(nullptr); break; case 16: about(); break; case 17: terminate(); break; case 18: menuEditorControl(nullptr); break; case 19: menuAgentConfig(nullptr); break;
    }
}

static bool closing = false;
void ChromaFilmAppDelegate::terminate() {
    if (closing) return;
    if (_switching || _migrating || _backingUp) { callJS_withDict(S("onToast"), dict({{S("message"), S("请等图库操作完成后再退出。")}})); return; }
    if (_singleActive || _batchActive) {
        NSAlert a; a.messageText = S("正在导出照片"); a.informativeText = S("退出时会等待当前照片完成，后续照片将不再导出。"); a.addButtonWithTitle(S("停止并退出")); a.addButtonWithTitle(S("继续导出"));
        if (a.runModal() != NSAlertFirstButtonReturn) return;
    }
    closing = true;
    webView->evaluateJavaScript_completionHandler(S("window.ChromaUI?.flushSaveEdit()"), [this](id, id error) {
        // The page posts its last edit through the main queue, so let that message arrive first.
        dispatch_async(dispatch_get_main_queue(), [=, this] { dispatch_async(_libQueue, [=, this] {
            retryPendingWrites(); const bool backup = error || _saveFailed || automaticBackup();
            dispatch_async(dispatch_get_main_queue(), [=, this] {
                if (_saveFailed || error || !backup) {
                    NSAlert a; a.messageText = S(backup ? "无法确认最后的编辑已保存" : "编辑已保存，但自动备份失败。"); a.addButtonWithTitle(S("仍然退出")); a.addButtonWithTitle(S("返回图库"));
                    if (a.runModal() != NSAlertFirstButtonReturn) { closing = false; return; }
                }
                quit();
            });
        }); });
    });
}
void ChromaFilmAppDelegate::quit() {
    setEditorControl(false); _batchCancelRequested = true; ++_latestLoadTicket; ShowWindow(shell.window, SW_HIDE);
    dispatch_async(_libQueue, [this] { dispatch_sync(_gpuQueue, [this] { if (_engine) cf_engine_destroy(_engine); _engine = nullptr; }); library->close(); dispatch_async(dispatch_get_main_queue(), [] { DestroyWindow(shell.window); }); });
}

static std::string read_text(const std::string& path) { id t = NSString::stringWithContentsOfFile_encoding(S(path), 4); return t ? t->str : ""; }
int ChromaFilmAppDelegate::start() {
    if (!openCatalog(false)) return 1;
    int argc = 0; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc); id urls = arr({}); const bool editorNow = argc > 1 && !wcscmp(argv[1], L"--editor");
    for (int i = 1; i < argc; ++i) if (id p = S(utf8(argv[i])); !p->hasPrefix(S("-")) && NSFileManager::defaultManager()->fileExistsAtPath(p)) urls->addObject(NSURL::fileURLWithPath(p->stringByStandardizingPath()));
    LocalFree(argv); if (urls->count()) pendingOpenURLs = urls;
    const char* snap = getenv("CHROMAFILM_SNAPSHOT_OUT"); _snapshotMode = snap && *snap;
    shell.on.message = [](id body) {
        if (body[S("action")]->isEqual(S("windowsMenu"))) { activeController->windowsMenu(body[S("item")]->intValue()); return; }
        WKScriptMessage m{body}; activeController->userContentController_didReceiveScriptMessage(nullptr, &m);
    };
    shell.on.request = [](const WebRequest& r) { activeController->serve(r); };
    shell.on.dropped = [](id u) { activeController->handleDroppedFileURLs(u); };
    shell.on.hover = [](bool h) { activeController->handleDragHover(h); };
    shell.on.close = [] { activeController->terminate(); };
    shell.on.moved = [] { activeController->applyMetalCanvasPresentation(); };
    std::string error; id data = cachesBase->stringByDeletingLastPathComponent()->stringByAppendingPathComponent(S("WebView2"));
    if (!shell.create("Koma", data->str, read_text(resourceRoot->str + "\\web\\windows.js"), !_snapshotMode, error)) {
        koma_message(S("无法启动界面"), S("Koma 需要 Microsoft Edge WebView2 运行时，请安装或修复后重试。（" + error + "）")); return 1;
    }
    attach(); shell.load(); if (editorControlGranted() || editorNow) setEditorControl(true);
    std::thread([] { for (;;) { Sleep(3000);
        MEMORYSTATUSEX m{sizeof m}; GlobalMemoryStatusEx(&m); const bool tight = m.ullAvailPageFile < (1ull << 30), low = tight || m.ullAvailPhys < (500ull << 20);
        const unsigned long level = tight ? DISPATCH_MEMORYPRESSURE_CRITICAL : low ? DISPATCH_MEMORYPRESSURE_WARN : 0; auto* c = activeController; if (c->_pressure != level) c->handleMemoryPressure(level); } }).detach();
    if (_snapshotMode) {
        const char* recipe = getenv("CHROMAFILM_RECIPE"); const char* cmd = getenv("CHROMAFILM_UI_CMD"); const char* wait = getenv("CHROMAFILM_WAIT_MS"); id out = S(snap);
        if (cmd && *cmd) pendingSnapshotCommand = S(cmd);
        if (recipe && *recipe) { id js = S("window.ChromaUI && window.ChromaUI.selectRecipe('" + std::string(recipe) + "');"); dispatch_after(1400000000ll, dispatch_get_main_queue(), [=, this] { evalJS(js); }); }
        dispatch_after(int64_t((wait && *wait ? atof(wait) : 3200) * 1e6), dispatch_get_main_queue(), [=] { shell.capture(out, [](bool ok) { fprintf(stderr, ok ? "SNAPSHOT_OK\n" : "SNAPSHOT_ERR\n"); activeController->quit(); }); });
    }
    return shell_run();
}

// MCP configuration as text for the clipboard.
void ChromaFilmAppDelegate::menuAgentConfig(id) {
    const bool en = activeLanguage()->isEqualToString(S("en"));
    auto choose = [&](const char* title, bool create) -> id {
        auto* p = NSOpenPanel::openPanel(); p->canChooseFiles = false; p->canChooseDirectories = true; p->canCreateDirectories = create; p->title = S(title);
        return p->runModal() == NSModalResponseOK ? p->URL : id();
    };
    id source = choose(en ? "Input folder that the Agent may read" : "选择允许 Agent 读取照片的文件夹（建议单独建一个）", false); if (!source) return;
    id output = choose(en ? "Output folder for previews and exports" : "选择保存预览和成片的文件夹", true); if (!output) return;
    NSAlert a; NSPopUpButton* what = NSPopUpButton::alloc();
    a.messageText = S(en ? "Copy Koma MCP Configuration" : "复制 Koma 的 MCP 配置");
    a.informativeText = S((en ? "Input folder: " : "读取照片　") + source->path()->str + (en ? "\nOutput folder: " : "\n保存结果　") + output->path()->str + (en
        ? "\n\nWith preview images on, your Agent may send preview JPEGs to its cloud model. Window control lets local programs under your Windows account switch, edit, rate and export library photos; it stays on until you turn it off in this menu."
        : "\n\n允许返回预览图后，所用 Agent 可能将预览图发送给云端模型。开启窗口控制后，本机同账户程序可切换图库照片、修改并保存编辑、选片打星、管理副本和批量导出；切换图库和重启后仍允许，可从菜单撤销。"));
    what->addItemWithTitle(S(en ? "Preview images and window control" : "返回预览图，并允许控制编辑窗口")); what->addItemWithTitle(S(en ? "Preview images only" : "只返回预览图"));
    what->addItemWithTitle(S(en ? "Window control only" : "只允许控制编辑窗口")); what->addItemWithTitle(S(en ? "Neither" : "都不需要"));
    what->selectItemAtIndex(editorControlGranted() ? 0 : 1); a.accessoryView = what;
    a.addButtonWithTitle(S(en ? "Copy JSON Configuration" : "复制 JSON 配置")); a.addButtonWithTitle(S(en ? "Copy Claude Code Command" : "复制 Claude Code 命令")); a.addButtonWithTitle(S(en ? "Copy Codex Command" : "复制 Codex 命令")); a.addButtonWithTitle(S(en ? "Cancel" : "取消"));
    const int r = a.runModal(); if (r < NSAlertFirstButtonReturn || r > NSAlertThirdButtonReturn) return;
    const int k = what->indexOfSelectedItem(); const bool images = k <= 1, editor = k == 0 || k == 2;
    if (!rememberEditorControl(editor)) return;
    std::string text = agentConfig(source, output, images, editor)->str;
    if (r != NSAlertFirstButtonReturn) {
        text = r == NSAlertSecondButtonReturn ? "claude mcp add koma -- " : "codex mcp add koma -- ";
        auto quote = [&](const std::string& s) { text += "\"" + s + "\" "; };
        quote(NSBundle::mainBundle()->executablePath()->str); text += "--mcp "; quote(source->path()->str); quote(output->path()->str); if (images) text += "--include-images "; if (editor) text += "--editor"; while (text.back() == ' ') text.pop_back();
    }
    const std::wstring w = wide(text); bool ok = false;
    if (HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * 2)) {
        memcpy(GlobalLock(m), w.c_str(), (w.size() + 1) * 2); GlobalUnlock(m);
        if (OpenClipboard(shell.window)) { EmptyClipboard(); ok = SetClipboardData(CF_UNICODETEXT, m) != nullptr; CloseClipboard(); }
        if (!ok) GlobalFree(m);
    }
    callJS_withDict(S("onToast"), dict({{S("message"), S(ok ? (en ? "Copied." : "已复制。") : (en ? "Failed to write to clipboard" : "无法写入剪贴板"))}}));
}

#undef self
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    setvbuf(stderr, nullptr, _IONBF, 0);
    int argc = 0; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc > 1 && (!wcscmp(argv[1], L"--mcp") || !wcscmp(argv[1], L"--agent") || !wcscmp(argv[1], L"--mcp-config"))) {
        if (_fileno(stdout) < 0 && AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f; freopen_s(&f, "CONOUT$", "w", stdout); freopen_s(&f, "CONOUT$", "w", stderr); }
        else { _setmode(_fileno(stdin), _O_BINARY); _setmode(_fileno(stdout), _O_BINARY); }
        (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED); id args = arr({}); for (int i = 0; i < argc; ++i) args->addObject(S(utf8(argv[i])));
        activeController = new ChromaFilmAppDelegate; const int code = activeController->runAgent(args); fflush(nullptr); TerminateProcess(GetCurrentProcess(), UINT(code)); return code;
    }
    if (FAILED(OleInitialize(nullptr))) return 1;
    const int code = (new ChromaFilmAppDelegate)->start();
    fflush(nullptr); TerminateProcess(GetCurrentProcess(), UINT(code)); return code;   // worker threads hold no unsaved state by now
}
