// Film borders, date stamps, mounts, diptychs and contact sheets: CFMount.mm and CFFilmFrame.mm in their generated form.
#include "foundation.hpp"
#include <array>
#include <ctime>
#include "KomaLensDB.hpp"
#include "frame.hpp"
inline tm* localtime_r(const time_t* t, tm* out) { return localtime_s(out, t) ? nullptr : out; }
static id clean(const id& raw) {
    if (!raw->is(cls_NSString)) return S("");
    std::string s = raw->stringByTrimmingCharactersInSet(0)->str; for (char& c : s) if (uint8_t(c) < 32 || c == 127) c = ' ';
    return S(s);
}
CGSize cf_mount_extent(CGSize input, const CFFilmFrameOptions& opt);
CGImageRef cf_mount_photo(CGImageRef photo, const CFFilmFrameOptions& opt, bool bits16, CFFrameInset* inset);
#include "CFMount.cpp.inc"
#include "CFFilmFrame.cpp.inc"


// cf_photo_metadata and cf_extract_photo_date_ymd read the same EXIF fields as CFMount.mm and CFFilmFrame.mm.
id cf_photo_metadata(id path) {
    if (!path->length()) return dict({});
    const Exif e = read_exif(path->str); id data = dict({});
    auto text = [](std::string s) { return clean(S(std::move(s))); };
    id make = text(e.text(false, 0x10F)), model = text(e.text(false, 0x110)), lens = text(e.text(true, 0xA434));
    if (make->length() && !model->lowercaseString()->hasPrefix(make->lowercaseString())) model = text(make->str + " " + model->str);
    if (model->length()) data[S("camera")] = model;
    if (lens->length()) data[S("lens")] = lens;
    const double mm = e.number(true, 0x920A), f = e.number(true, 0x829D), time = e.number(true, 0x829A), isoValue = e.number(true, 0x8827);
    if (mm > 0) { data[S("focal")] = NSString::stringWithFormat(S("%.4gmm"), mm); data[S("focalMm")] = num(mm); }
    if (f > 0) { data[S("aperture")] = NSString::stringWithFormat(S("f/%.1f"), f); data[S("fNumber")] = num(f); }
    data[S("lensProfile")] = KomaLensDB::match(data[S("camera")], data[S("lens")], mm, f);
    if (time > 0) data[S("shutter")] = time <= .25 && fabs(1 / time - round(1 / time)) < .05 ? NSString::stringWithFormat(S("1/%.0fs"), 1 / time) : NSString::stringWithFormat(S("%.3gs"), time);
    if (isoValue > 0) data[S("iso")] = NSString::stringWithFormat(S("ISO %.0f"), isoValue);
    id date = text(e.text(true, 0x9003)); if (!date->length()) date = text(e.text(true, 0x9004));
    if (date->length() >= 10 && date->intValue() > 0) data[S("date")] = date->substringToIndex(10)->stringByReplacingOccurrencesOfString_withString(S(":"), S("."));
    return data;
}
std::string cf_extract_photo_date_ymd(id path, id capturedAt) {
    int y = 0, m = 0, d = 0; bool ok = false;
    if (capturedAt->length() >= 8) parse_ymd_digits(capturedAt->str, y, m, d, ok);
    if (!ok && path->length()) parse_ymd_digits(read_exif(path->str).captured(), y, m, d, ok);
    if (!ok) {
        id modified = path->length() ? NSFileManager::defaultManager()->attributesOfItemAtPath(path)[NSFileModificationDate] : Ref(nullptr);
        const time_t t = modified ? time_t(modified->timeIntervalSince1970()) : time(nullptr); tm local{}; localtime_s(&local, &t);
        y = local.tm_year + 1900; m = local.tm_mon + 1; d = local.tm_mday;
    }
    char buf[32]; snprintf(buf, sizeof buf, "%04d-%02d-%02d", y, m, d); return buf;
}
