// CFFilmFrame.hpp for Windows: the original declarations. frame.cpp holds the generated drawing code.
#pragma once
#include "graphics.hpp"
struct CFFilmFrameOptions {
    id corrections, mount, metadata;
    bool enable_film_border = false, enable_date_back = false;
    float format_width_mm = 36.0f;
    int date_style = 0;
    std::string date_text, captured_at;
    int frame_number = 24;
    std::string recipe_id = "portra400_documentary", film_code = "KODAK PORTRA 400";
};
struct CFFrameInset { float top = 0, right = 0, bottom = 0, left = 0; };
void cf_parse_film_frame_options(id dict, id fallbackCapturedAt, id photoIdOrName, CFFilmFrameOptions* out, id metadata = nullptr);
CGSize cf_frame_extent(CGSize input, const CFFilmFrameOptions& opt);
CGImageRef cf_apply_film_frame(CGImageRef photo, const CFFilmFrameOptions& opt, bool bits16, CFFrameInset* inset);
id cf_photo_metadata(id path);
std::string cf_extract_photo_date_ymd(id path, id capturedAt);
std::string cf_format_quartz_date(const std::string& rawDate, int dateStyle);
CGImageRef cf_compose_half_frame_diptych(CGImageRef left, CGImageRef right, const CFFilmFrameOptions& opt, bool bits16, double septumPct, int style, bool crop34);
CGImageRef cf_render_contact_sheet(id items, id title, int theme, bool bits16);
