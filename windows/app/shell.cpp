#include "shell.hpp"
#undef self
#undef __attribute__
#include "chromafilm_metal.h"
namespace KomaOutput { bool describe(CGSize extent, const id& settings, std::string& text); }
#include "../../platform/windows/KomaWinDisplayCMS.hpp"
#include "../third_party/webview2/WebView2Min.h"
#include <DirectXPackedVector.h>
#include <commctrl.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dxgi1_6.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <wrl/implements.h>
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::RuntimeClass; using Microsoft::WRL::RuntimeClassFlags; using Microsoft::WRL::ClassicCom; using Microsoft::WRL::Make;

AppShell shell;
const id UTTypeImage = S("image"), UTTypeRAWImage = S("raw"), UTTypeFolder = S("folder"), UTTypeJPEG = S("jpg"), UTTypePNG = S("png"), UTTypeTIFF = S("tif");
static bool english() {
    if (const char* e = getenv("KOMA_LANG"); e && *e) return !_strnicmp(e, "en", 2);
    return NSUserDefaults::standardUserDefaults()->stringForKey(S("koma.lang"))->isEqual(S("en"));
}
static const wchar_t* tr(const wchar_t* zh, const wchar_t* en) { return english() ? en : zh; }

// ---- Alerts ---------------------------------------------------------------
int NSAlert::runModal() {
    std::vector<std::wstring> text; std::vector<TASKDIALOG_BUTTON> bs, rs;
    if (buttons.empty()) buttons.push_back(S(english() ? "OK" : "好"));
    text.reserve(64);
    for (size_t i = 0; i < buttons.size(); ++i) { text.push_back(wide(buttons[i]->str)); bs.push_back({NSAlertFirstButtonReturn + int(i), text.back().c_str()}); }
    std::vector<std::wstring> names;
    if (accessoryView) { for (auto& t : accessoryView->titles) names.push_back(wide(t->str)); for (size_t i = 0; i < names.size(); ++i) rs.push_back({100 + int(i), names[i].c_str()}); }
    const auto head = wide(messageText->str), body = wide(informativeText->str), more = wide(details->str);
    TASKDIALOGCONFIG c{sizeof c};
    c.hwndParent = shell.window; c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT;
    if (!more.empty()) c.dwFlags |= TDF_EXPANDED_BY_DEFAULT;
    c.pszWindowTitle = L"Koma"; c.pszMainInstruction = head.c_str(); c.pszContent = body.c_str(); c.pszExpandedInformation = more.empty() ? nullptr : more.c_str();
    c.cButtons = UINT(bs.size()); c.pButtons = bs.data(); c.nDefaultButton = NSAlertFirstButtonReturn;
    if (!rs.empty()) { c.cRadioButtons = UINT(rs.size()); c.pRadioButtons = rs.data(); c.nDefaultRadioButton = 100 + accessoryView->selected; }
    int hit = 0, radio = 100;
    if (FAILED(TaskDialogIndirect(&c, &hit, &radio, nullptr))) hit = MessageBoxW(shell.window, (head + L"\n\n" + body).c_str(), L"Koma", MB_OKCANCEL) == IDOK ? NSAlertFirstButtonReturn : IDCANCEL;
    if (accessoryView) accessoryView->selected = radio - 100;
    return hit == IDCANCEL ? (buttons.size() > 1 ? NSAlertSecondButtonReturn : NSAlertFirstButtonReturn) : hit;
}
// Sheets on the Mac return at once and report later; keep that order.
template<class T> static void sheet(T* panel, ModalHandler done) { dispatch_async(dispatch_get_main_queue(), [=] { const int r = panel->runModal(); if (done) done(r); }); }
void NSAlert::beginSheetModalForWindow_completionHandler(HWND, ModalHandler done) { sheet(this, std::move(done)); }
void koma_message(const id& title, const id& text) { NSAlert a; a.messageText = title; a.informativeText = text; a.runModal(); }

// ---- File dialogs -----------------------------------------------------------
namespace {
enum { cFormat = 100, cSpace, cQuality, cMode, cA, cB, cEnlarge, cKeep, cGPS, cEstimate, cFolder, cHDR, cGroup = 200 };
struct Choice { DWORD format = 0, space = 0, mode = 0; int quality = 95, a = 2048, b = 2048; BOOL enlarge = FALSE, keep = TRUE, gps = TRUE, hdr = FALSE; } last;

bool lossy(DWORD format) { return format == 0 || format == 3; }
const wchar_t* const outputExtension[] = {L"jpg", L"png", L"tif", L"heic"};
void enable_quality(IFileDialogCustomize* c, DWORD format) { for (DWORD ctl : {DWORD(cQuality), DWORD(cHDR)}) c->SetControlState(ctl, lossy(format) ? CDCS_ENABLEDVISIBLE : CDCS_VISIBLE); }
struct DialogEvents : RuntimeClass<RuntimeClassFlags<ClassicCom>, IFileDialogEvents, IFileDialogControlEvents> {
    NSSavePanel* panel; KomaOutputView* view; bool folderInstead = false; DWORD lastMode = 0; Choice chosen; std::wstring shown;
    DialogEvents(NSSavePanel* p) : panel(p), view(p->accessoryView), lastMode(last.mode) {}
    static bool number(IFileDialogCustomize* c, DWORD ctl, int hi, int& out) {
        LPWSTR t = nullptr; if (FAILED(c->GetEditBoxText(ctl, &t)) || !t) return false;
        std::wstring s = t; CoTaskMemFree(t);
        if (s.empty() || s.size() > 5 || s.find_first_not_of(L"0123456789") != s.npos) return false;
        out = _wtoi(s.c_str()); return out >= 1 && out <= hi;
    }
    bool read(IFileDialogCustomize* c, id& settings, std::wstring& problem) {
        Choice v = last;
        c->GetSelectedControlItem(cFormat, &v.format); c->GetSelectedControlItem(cSpace, &v.space); c->GetSelectedControlItem(cMode, &v.mode);
        c->GetCheckButtonState(cEnlarge, &v.enlarge); c->GetCheckButtonState(cKeep, &v.keep); c->GetCheckButtonState(cGPS, &v.gps); c->GetCheckButtonState(cHDR, &v.hdr);
        if (!number(c, cQuality, 100, v.quality)) { problem = tr(L"请输入 1 至 100 的整数压缩质量", L"Enter a quality from 1 to 100"); return false; }
        const int hi = v.mode == 6 ? 400 : 32768;
        if ((v.mode && !number(c, cA, hi, v.a)) || (v.mode == 5 && !number(c, cB, hi, v.b))) {
            problem = v.mode == 6 ? tr(L"请输入 1 至 400 的整数百分比", L"Enter a percentage from 1 to 400") : tr(L"请输入 1 至 32768 的整数像素值", L"Enter a size from 1 to 32768 pixels"); return false;
        }
        static const char* spaces[] = {"sRGB", "displayP3", "adobeRGB", "proPhotoRGB"}; static const char* keys[] = {"", "longEdge", "shortEdge", "width", "height", "width", "percent"};
        settings = dict({{S("colorSpace"), S(spaces[v.space & 3])}, {S("jpegQuality"), num(v.quality)}, {S("allowUpscale"), num(bool(v.enlarge))}, {S("hdrGainMap"), num(v.hdr && lossy(v.format))},
                         {S("keepMetadata"), num(bool(v.keep))}, {S("stripGPS"), num(bool(v.gps))}});
        if (v.mode) settings->set(S(keys[v.mode]), num(v.a));
        if (v.mode == 5) settings->set(S("height"), num(v.b));
        std::string text;
        if (view->extent.width > 0 && !KomaOutput::describe(view->extent, settings, text)) { problem = wide(text); return false; }
        if (!text.empty()) label(c, wide(text));
        view->format = int(v.format); chosen = v;
        return true;
    }
    void refresh(IFileDialogCustomize* c) { id s; std::wstring p; if (!read(c, s, p) && !p.empty()) label(c, p); }
    void label(IFileDialogCustomize* c, const std::wstring& t) { if (t != shown) { shown = t; c->SetControlLabel(cEstimate, t.c_str()); } }
    STDMETHODIMP OnFileOk(IFileDialog* d) override {
        if (!view) return S_OK;
        ComPtr<IFileDialogCustomize> c; d->QueryInterface(IID_PPV_ARGS(&c));
        id s; std::wstring problem;
        if (read(c.Get(), s, problem)) { view->chosen = s; last = chosen; return S_OK; }
        HWND w = nullptr; ComPtr<IOleWindow> o; if (SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&o)))) o->GetWindow(&w);
        MessageBoxW(w, problem.c_str(), L"Koma", MB_ICONWARNING);
        return S_FALSE;
    }
    STDMETHODIMP OnFolderChanging(IFileDialog*, IShellItem*) override { return S_OK; }
    STDMETHODIMP OnFolderChange(IFileDialog*) override { return S_OK; }
    STDMETHODIMP OnSelectionChange(IFileDialog*) override { return S_OK; }
    STDMETHODIMP OnShareViolation(IFileDialog*, IShellItem*, FDE_SHAREVIOLATION_RESPONSE*) override { return E_NOTIMPL; }
    STDMETHODIMP OnTypeChange(IFileDialog* d) override {       // the system's file type list and our format list show the same choice
        ComPtr<IFileDialogCustomize> c; UINT i = 0; DWORD now = 0;
        if (!view || !panel->save || FAILED(d->QueryInterface(IID_PPV_ARGS(&c))) || FAILED(d->GetFileTypeIndex(&i)) || !i || FAILED(c->GetSelectedControlItem(cFormat, &now)) || now == i - 1) return S_OK;
        c->SetSelectedControlItem(cFormat, i - 1); enable_quality(c.Get(), i - 1); refresh(c.Get());
        return S_OK;
    }
    STDMETHODIMP OnOverwrite(IFileDialog*, IShellItem*, FDE_OVERWRITE_RESPONSE* r) override { *r = FDEOR_ACCEPT; return S_OK; }   // numbered, never replaced
    STDMETHODIMP OnItemSelected(IFileDialogCustomize* c, DWORD ctl, DWORD item) override {
        if (ctl == cMode) {
            if (item == 6) c->SetEditBoxText(cA, L"75"); else if (lastMode == 6) c->SetEditBoxText(cA, L"2048");
            lastMode = item;
            c->SetControlState(cA, item ? CDCS_ENABLEDVISIBLE : CDCS_VISIBLE); c->SetControlState(cB, item == 5 ? CDCS_ENABLEDVISIBLE : CDCS_VISIBLE); c->SetControlState(cEnlarge, item ? CDCS_ENABLEDVISIBLE : CDCS_VISIBLE);
        }
        if (ctl == cFormat) {
            enable_quality(c, item);
            ComPtr<IFileDialog> d; auto* ext = outputExtension;
            if (panel->save && SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&d)))) {
                LPWSTR n = nullptr; d->SetDefaultExtension(ext[item]); d->SetFileTypeIndex(item + 1);
                if (SUCCEEDED(d->GetFileName(&n)) && n) { std::string s = S(utf8(n))->stringByDeletingPathExtension()->str + "." + utf8(ext[item]); CoTaskMemFree(n); d->SetFileName(wide(s).c_str()); }
            }
        }
        refresh(c); return S_OK;
    }
    STDMETHODIMP OnButtonClicked(IFileDialogCustomize* c, DWORD ctl) override {
        if (ctl == cFolder) { folderInstead = true; ComPtr<IFileDialog> d; if (SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&d)))) d->Close(S_FALSE); }
        return S_OK;
    }
    STDMETHODIMP OnCheckButtonToggled(IFileDialogCustomize* c, DWORD, BOOL) override { refresh(c); return S_OK; }
    STDMETHODIMP OnControlActivating(IFileDialogCustomize*, DWORD) override { return S_OK; }
};
void add_output_controls(IFileDialogCustomize* c) {
    auto combo = [&](DWORD ctl, const wchar_t* label, std::initializer_list<const wchar_t*> items, DWORD sel) {
        c->StartVisualGroup(ctl + cGroup, label); c->AddComboBox(ctl); DWORD i = 0; for (auto t : items) c->AddControlItem(ctl, i++, t); c->SetSelectedControlItem(ctl, sel); c->EndVisualGroup();
    };
    auto edit = [&](DWORD ctl, const wchar_t* label, int v) { c->StartVisualGroup(ctl + cGroup, label); c->AddEditBox(ctl, std::to_wstring(v).c_str()); c->EndVisualGroup(); };
    combo(cFormat, tr(L"文件格式", L"Format"), {tr(L"JPEG · 8 位", L"JPEG · 8-bit"), tr(L"PNG · 8 位无损", L"PNG · 8-bit Lossless"), tr(L"TIFF · 16 位", L"TIFF · 16-bit"), tr(L"HEIC · 10 位", L"HEIC · 10-bit")}, last.format);
    combo(cSpace, tr(L"色彩空间", L"Color Space"), {L"sRGB", L"Display P3", L"Adobe RGB (1998)", L"ProPhoto RGB (ROMM)"}, last.space);
    edit(cQuality, tr(L"压缩质量", L"Quality"), last.quality);
    combo(cMode, tr(L"输出尺寸", L"Size"), {tr(L"原始尺寸", L"Original"), tr(L"长边", L"Long Edge"), tr(L"短边", L"Short Edge"), tr(L"宽度", L"Width"), tr(L"高度", L"Height"), tr(L"适合方框", L"Fit Box"), tr(L"百分比", L"Percent")}, last.mode);
    edit(cA, tr(L"数值（px 或 %）", L"Value (px or %)"), last.a); edit(cB, tr(L"方框高度（px）", L"Box Height (px)"), last.b);
    c->AddCheckButton(cEnlarge, tr(L"允许放大小图", L"Allow upscaling"), last.enlarge);
    c->AddCheckButton(cKeep, tr(L"保留拍摄元数据 (EXIF)", L"Keep Metadata (EXIF)"), last.keep);
    c->AddCheckButton(cGPS, tr(L"移除 GPS 位置", L"Strip GPS Location"), last.gps);
    c->AddCheckButton(cHDR, tr(L"嵌入 HDR 增益图（JPEG / HEIC 高光）", L"HDR Gain Map (JPEG / HEIC highlights)"), last.hdr);
    c->AddText(cEstimate, tr(L"按成片尺寸等比输出，嵌入所选色彩配置", L"Scaled in proportion, with the chosen color profile"));
    c->SetControlState(cA, last.mode ? CDCS_ENABLEDVISIBLE : CDCS_VISIBLE); c->SetControlState(cB, last.mode == 5 ? CDCS_ENABLEDVISIBLE : CDCS_VISIBLE);
    c->SetControlState(cEnlarge, last.mode ? CDCS_ENABLEDVISIBLE : CDCS_VISIBLE); enable_quality(c, last.format);
}
std::string shell_path(IShellItem* i) { LPWSTR p = nullptr; if (!i || FAILED(i->GetDisplayName(SIGDN_FILESYSPATH, &p))) return {}; std::string s = utf8(p); CoTaskMemFree(p); return s; }
}
int NSSavePanel::runModal() {
    ComPtr<IFileDialog> d;
    if (FAILED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return NSModalResponseCancel;
    const bool folder = !save && canChooseDirectories && !canChooseFiles, either = !save && canChooseDirectories && canChooseFiles;
    DWORD o = 0; d->GetOptions(&o);
    o |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR; o &= ~DWORD(FOS_OVERWRITEPROMPT);
    if (folder) o |= FOS_PICKFOLDERS;
    if (allowsMultipleSelection) o |= FOS_ALLOWMULTISELECT;
    if (!save) o |= FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST;
    d->SetOptions(o);
    std::wstring head = wide(title->str); if (message) head += (head.empty() ? L"" : L" — ") + wide(message->str);
    std::replace(head.begin(), head.end(), L'\n', L' ');
    if (!head.empty()) d->SetTitle(head.c_str());
    if (prompt) d->SetOkButtonLabel(wide(prompt->str).c_str());
    if (nameFieldStringValue) d->SetFileName(wide(nameFieldStringValue->str).c_str());
    if (directoryURL) { ComPtr<IShellItem> i; if (SUCCEEDED(SHCreateItemFromParsingName(wide(directoryURL->str).c_str(), nullptr, IID_PPV_ARGS(&i)))) d->SetFolder(i.Get()); }
    static const COMDLG_FILTERSPEC outputs[] = {{L"JPEG", L"*.jpg;*.jpeg"}, {L"PNG", L"*.png"}, {L"TIFF", L"*.tif;*.tiff"}, {L"HEIC", L"*.heic"}};
    static const COMDLG_FILTERSPEC photos[] = {{L"照片 / Photos", L"*.jpg;*.jpeg;*.png;*.tif;*.tiff;*.heic;*.heif;*.webp;*.dng;*.cr2;*.cr3;*.nef;*.arw;*.raf;*.rw2;*.orf;*.pef;*.srw;*.mrw"}, {L"*.*", L"*.*"}};
    static const COMDLG_FILTERSPEC others[] = {{L"Lightroom Classic / Capture One", L"*.lrcat;*.cocatalogdb;*.cosessiondb"}};
    static const COMDLG_FILTERSPEC catalogs[] = {{L"Koma (*.sqlite)", L"*.sqlite"}};
    if (save) { auto* ext = outputExtension; const DWORD format = accessoryView ? last.format : 0; d->SetFileTypes(accessoryView ? 4 : 3, outputs); d->SetFileTypeIndex(format + 1); d->SetDefaultExtension(ext[format]);
        if (nameFieldStringValue) d->SetFileName(wide(nameFieldStringValue->stringByDeletingPathExtension()->str + "." + utf8(ext[format])).c_str()); }
    else if (allowedContentTypes->containsObject(S("sqlite"))) d->SetFileTypes(1, catalogs);
    else if (allowedContentTypes->containsObject(S("lrcat"))) d->SetFileTypes(1, others);
    else if (!folder) d->SetFileTypes(2, photos);
    ComPtr<IFileDialogCustomize> c; d.As(&c);
    if (accessoryView) add_output_controls(c.Get());
    if (either) c->AddPushButton(cFolder, tr(L"改为导入整个文件夹…", L"Import a whole folder instead…"));
    auto events = Make<DialogEvents>(this); DWORD cookie = 0; d->Advise(events.Get(), &cookie);
    // Edit boxes report nothing while the user types, so the size estimate is read on a timer.
    static DialogEvents* live; static IFileDialogCustomize* controls; UINT_PTR timer = 0;
    if (accessoryView) { events->refresh(c.Get()); live = events.Get(); controls = c.Get(); timer = SetTimer(nullptr, 0, 300, [](HWND, UINT, UINT_PTR, DWORD) { if (live) live->refresh(controls); }); }
    const HRESULT hr = d->Show(shell.window);
    if (timer) { KillTimer(nullptr, timer); live = nullptr; }
    d->Unadvise(cookie);
    if (events->folderInstead) {
        NSOpenPanel p; p.save = false; p.canChooseFiles = false; p.canChooseDirectories = p.allowsMultipleSelection = true; p.title = title; p.prompt = prompt;
        const int r = p.runModal(); URL = p.URL; URLs = p.URLs; return r;
    }
    if (hr != S_OK) return NSModalResponseCancel;
    URLs = arr({});
    if (save) { ComPtr<IShellItem> i; if (SUCCEEDED(d->GetResult(&i))) URLs->addObject(nilObject.url(S(shell_path(i.Get())))); }
    else {
        ComPtr<IFileOpenDialog> od; ComPtr<IShellItemArray> list; DWORD n = 0; d.As(&od);
        if (SUCCEEDED(od->GetResults(&list))) list->GetCount(&n);
        for (DWORD k = 0; k < n; ++k) { ComPtr<IShellItem> i; if (SUCCEEDED(list->GetItemAt(k, &i))) if (auto p = shell_path(i.Get()); !p.empty()) URLs->addObject(nilObject.url(S(p))); }
    }
    URL = URLs->firstObject();
    return URL && !URL->str.empty() ? NSModalResponseOK : NSModalResponseCancel;
}
void NSSavePanel::beginSheetModalForWindow_completionHandler(HWND, ModalHandler done) { sheet(this, std::move(done)); }
void NSWorkspace::activateFileViewerSelectingURLs(const id& urls) {
    PIDLIST_ABSOLUTE p = ILCreateFromPathW(wide(urls->firstObject()->str).c_str());
    if (p) { SHOpenFolderAndSelectItems(p, 0, nullptr, 0); ILFree(p); }
}

// ---- Canvas -------------------------------------------------------------------
static ComPtr<ID3D11Device> d3d; static ComPtr<ID3D11DeviceContext> ctx; static ComPtr<IDCompositionDevice> comp;
static ComPtr<IDCompositionTarget> target; static ComPtr<IDCompositionVisual> root, canvasVisual, webVisual;
static double window_scale() { return GetDpiForWindow(shell.window) / 96.0; }

// The viewport part of platform/macos/KomaMetalCanvas.mm, followed by the conversion that macOS leaves to ColorSync.
static const char canvasShader[] = R"(
cbuffer U : register(b0) { uint compareEnabled; float splitRatio, zoomScale, aspectRatio; float panX, panY, viewWidth, edrHeadroom; float white; uint useLut; float2 pad; };
Texture2D<float4> primaryTex : register(t0); Texture2D<float4> compareTex : register(t1); Texture3D<float4> lut : register(t2); SamplerState samp : register(s0);
struct V { float4 position : SV_Position; float2 uv : TEXCOORD0; };
V vs(uint i : SV_VertexID) { float2 p = float2(i == 2 ? 3 : -1, i == 1 ? 3 : -1); V o; o.position = float4(p, 0, 1); o.uv = float2(p.x * .5 + .5, .5 - p.y * .5); return o; }
float3 encode(float3 c) { c = saturate(c); return c <= .0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - .055; }
float3 decode(float3 c) { return c <= .04045 ? c / 12.92 : pow((c + .055) / 1.055, 2.4); }
float4 ps(V v) : SV_Target {
    float2 centered = v.uv - .5;
    if (aspectRatio > 1) centered.y *= aspectRatio; else if (aspectRatio > 0) centered.x /= aspectRatio;
    float2 uv = centered / max(zoomScale, .05) + .5 - float2(panX, panY);
    float3 c = .018;
    if (all(uv >= 0) && all(uv <= 1)) {
        c = (compareEnabled && v.uv.x < splitRatio) ? compareTex.SampleLevel(samp, uv, 0).rgb : primaryTex.SampleLevel(samp, uv, 0).rgb;
        if (edrHeadroom > 1.01) {
            float lum = dot(max(c, 0), float3(0.2289745641, 0.6917385218, 0.0792869141)), t = saturate((lum - .7) / .3), knee = t * t * (3 - 2 * t);
            c *= 1 + (edrHeadroom - 1) * .8 * pow(knee, 1.4);
        }
        if (compareEnabled && abs(v.uv.x - splitRatio) * max(viewWidth, 1) < 1) c = lerp(c, .75, .8);
    }
    if (useLut) return float4(decode(lut.SampleLevel(samp, (encode(c) * 32 + .5) / 33, 0).rgb), 1);
    return float4(dot(c, float3(1.2249401763, -0.2249401763, 0)), dot(c, float3(-0.0420569547, 1.0420569547, 0)), dot(c, float3(-0.0196375546, -0.0786360454, 1.0982736000)), 1) * float4(white.xxx, 1);
}
)";
struct CanvasUniforms { UINT compare; float split, zoom, aspect, panX, panY, viewWidth, headroom, white; UINT useLut; float pad[2]; };
struct MetalCanvas::Core {
    ComPtr<IDXGISwapChain3> chain; ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps; ComPtr<ID3D11SamplerState> samp; ComPtr<ID3D11Buffer> uniforms;
    struct Image { ComPtr<ID3D11Texture2D> tex; ComPtr<ID3D11ShaderResourceView> view; UINT w = 0, h = 0; } image[2];
    ComPtr<ID3D11ShaderResourceView> lut; koma::WinDisplayCmsController cms; UINT w = 0, h = 0; bool shown = false; float white = 1, headroom = 1; bool advanced = false, ready = false;

    bool init() {
        ComPtr<ID3DBlob> a, b, e; ComPtr<IDXGIDevice> dx; ComPtr<IDXGIAdapter> ad; ComPtr<IDXGIFactory2> f; ComPtr<IDXGISwapChain1> c1;
        if (FAILED(D3DCompile(canvasShader, sizeof canvasShader - 1, "canvas", nullptr, nullptr, "vs", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &a, &e)) ||
            FAILED(D3DCompile(canvasShader, sizeof canvasShader - 1, "canvas", nullptr, nullptr, "ps", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e))) { if (e) fprintf(stderr, "canvas: %s\n", static_cast<char*>(e->GetBufferPointer())); return false; }
        d3d->CreateVertexShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &vs); d3d->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps);
        D3D11_SAMPLER_DESC s{D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP}; d3d->CreateSamplerState(&s, &samp);
        D3D11_BUFFER_DESC u{sizeof(CanvasUniforms), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER}; d3d->CreateBuffer(&u, nullptr, &uniforms);
        d3d.As(&dx); dx->GetAdapter(&ad); ad->GetParent(IID_PPV_ARGS(&f));
        DXGI_SWAP_CHAIN_DESC1 d{16, 16, DXGI_FORMAT_R16G16B16A16_FLOAT, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_IGNORE};
        if (FAILED(f->CreateSwapChainForComposition(d3d.Get(), &d, nullptr, &c1)) || FAILED(c1.As(&chain))) return false;
        chain->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
        w = h = 16; canvasVisual->SetContent(chain.Get());
        return ready = vs && ps && samp && uniforms;
    }
    // Advanced colour monitors take scRGB and Windows converts. Otherwise the app applies the monitor profile itself.
    void monitor() {
        const auto& m = cms.update_for_window(shell.window, koma::ColorSpace::DisplayP3, false);
        advanced = m.state.advancedColorEnabled; white = advanced ? m.state.sdrWhiteLevelNits / 80 : 1; headroom = 1; lut.Reset();
        if (advanced) {
            ComPtr<IDXGIFactory1> f; ComPtr<IDXGIAdapter1> a; ComPtr<IDXGIOutput> o; const HMONITOR here = MonitorFromWindow(shell.window, MONITOR_DEFAULTTONEAREST);
            CreateDXGIFactory1(IID_PPV_ARGS(&f));
            for (UINT i = 0; f && f->EnumAdapters1(i, &a) == S_OK; ++i, a.Reset()) for (UINT k = 0; a->EnumOutputs(k, &o) == S_OK; ++k, o.Reset()) {
                ComPtr<IDXGIOutput6> o6; DXGI_OUTPUT_DESC1 d{};
                if (SUCCEEDED(o.As(&o6)) && SUCCEEDED(o6->GetDesc1(&d)) && d.Monitor == here && d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) headroom = std::max(1.f, d.MaxLuminance / std::max(80.f, m.state.sdrWhiteLevelNits));
            }
            return;
        }
        koma::DisplayLut33 own; const koma::DisplayLut33* use = &m.displayLut;
        if (!m.strategy.enableAppMonitorIccLut || !use->valid) {
            koma::IccMatrixTrcProfile srgb; const auto icc = koma::build_synthetic_icc_v4_para3(koma::bradford_d65_to_icc_d50().mul(koma::rgb_to_xyz_d65(koma::ColorSpace::SRGB)), {2.4f, 1 / 1.055f, .055f / 1.055f, 1 / 12.92f, .04045f});
            if (!koma::parse_icc_matrix_trc(icc.data(), icc.size(), srgb) || !koma::bake_display_lut_33(srgb, koma::ColorSpace::DisplayP3, own)) return;
            use = &own;
        }
        std::vector<float> px(33 * 33 * 33 * 4); for (size_t i = 0; i < 33 * 33 * 33; ++i) { std::copy_n(&use->data[3 * i], 3, &px[4 * i]); px[4 * i + 3] = 1; }
        D3D11_TEXTURE3D_DESC d{33, 33, 33, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE}; D3D11_SUBRESOURCE_DATA s{px.data(), 33 * 16, 33 * 33 * 16};
        ComPtr<ID3D11Texture3D> t; if (SUCCEEDED(d3d->CreateTexture3D(&d, &s, &t))) d3d->CreateShaderResourceView(t.Get(), nullptr, &lut);
    }
    void draw(const MetalCanvas& c) {
        ComPtr<ID3D11Texture2D> back; ComPtr<ID3D11RenderTargetView> rtv;
        if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back))) || FAILED(d3d->CreateRenderTargetView(back.Get(), nullptr, &rtv))) return;
        const Image& p = image[0]; const Image& q = image[1].view ? image[1] : image[0];
        CanvasUniforms u{c.compareEnabled, c.splitRatio, c.zoomScale, (float(p.w) / p.h) / (float(w) / h), float(c.panOffset.x), float(c.panOffset.y), float(w), c.edrEnabled ? headroom : 1, white, lut != nullptr};
        ctx->UpdateSubresource(uniforms.Get(), 0, nullptr, &u, 0, 0);
        D3D11_VIEWPORT v{0, 0, float(w), float(h), 0, 1}; ID3D11ShaderResourceView* t[] = {p.view.Get(), q.view.Get(), lut.Get()};
        ctx->RSSetViewports(1, &v); ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs.Get(), nullptr, 0); ctx->PSSetShader(ps.Get(), nullptr, 0); ctx->PSSetConstantBuffers(0, 1, uniforms.GetAddressOf()); ctx->PSSetSamplers(0, 1, samp.GetAddressOf());
        ctx->PSSetShaderResources(0, 3, t); ctx->Draw(3, 0); ctx->ClearState();
        chain->Present(0, 0);
    }
};
bool MetalCanvas::hasImage() const { return core && core->image[0].view; }
void MetalCanvas::uploadRGBAFloat32Buffer_width_height_isCompare(const float* px, uint32_t w, uint32_t h, bool compare) {
    if (!core || !px || !w || !h) return;
    std::vector<DirectX::PackedVector::HALF> half(size_t(w) * h * 4);
    DirectX::PackedVector::XMConvertFloatToHalfStream(half.data(), 2, px, 4, half.size());
    auto& i = core->image[compare];
    if (!i.tex || i.w != w || i.h != h) {
        D3D11_TEXTURE2D_DESC d{w, h, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
        i = {}; if (FAILED(d3d->CreateTexture2D(&d, nullptr, &i.tex)) || FAILED(d3d->CreateShaderResourceView(i.tex.Get(), nullptr, &i.view))) { i = {}; return; }
        i.w = w; i.h = h;
    }
    ctx->UpdateSubresource(i.tex.Get(), 0, nullptr, half.data(), w * 8, 0);
    if (core->shown) core->draw(*this);
}
void MetalCanvas::present(const NSRect* css) {
    if (!core) return;
    if (!css || !hasImage()) { if (core->shown) { core->shown = false; root->RemoveVisual(canvasVisual.Get()); comp->Commit(); } return; }
    const double k = window_scale(); const UINT w = UINT(std::max(1.0, std::round(css->size.width * k))), h = UINT(std::max(1.0, std::round(css->size.height * k)));
    if (w != core->w || h != core->h) { if (FAILED(core->chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0))) return; core->w = w; core->h = h; }
    core->draw(*this);
    canvasVisual->SetOffsetX(float(std::round(css->origin.x * k))); canvasVisual->SetOffsetY(float(std::round(css->origin.y * k)));
    if (!core->shown) { root->AddVisual(canvasVisual.Get(), FALSE, webVisual.Get()); core->shown = true; }
    comp->Commit();
}

// ---- WebView2 --------------------------------------------------------------------
template<class I, class F> struct Callback;
#define KOMA_CALLBACK(I, SIG, ARGS) template<class F> struct Callback<I, F> : RuntimeClass<RuntimeClassFlags<ClassicCom>, I> { F f; Callback(F f) : f(std::move(f)) {} HRESULT STDMETHODCALLTYPE Invoke SIG override { f ARGS; return S_OK; } }
#define KOMA_EVENT(I) KOMA_CALLBACK(I, (void* a, void* b), (a, b))
KOMA_CALLBACK(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, (HRESULT h, void* p), (h, p));
KOMA_CALLBACK(ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler, (HRESULT h, void* p), (h, p));
KOMA_CALLBACK(ICoreWebView2ExecuteScriptCompletedHandler, (HRESULT h, LPCWSTR p), (h, p));
KOMA_CALLBACK(ICoreWebView2CapturePreviewCompletedHandler, (HRESULT h), (h));
KOMA_EVENT(ICoreWebView2WebMessageReceivedEventHandler); KOMA_EVENT(ICoreWebView2WebResourceRequestedEventHandler); KOMA_EVENT(ICoreWebView2CursorChangedEventHandler);
KOMA_EVENT(ICoreWebView2ProcessFailedEventHandler); KOMA_EVENT(ICoreWebView2NavigationStartingEventHandler); KOMA_EVENT(ICoreWebView2NewWindowRequestedEventHandler);
template<class I, class F> ComPtr<I> callback(F f) { return Make<Callback<I, F>>(std::move(f)); }

static LPWSTR co_text(const wchar_t* s) { const size_t n = (wcslen(s) + 1) * 2; auto p = static_cast<LPWSTR>(CoTaskMemAlloc(n)); memcpy(p, s, n); return p; }
struct Scheme : RuntimeClass<RuntimeClassFlags<ClassicCom>, ICoreWebView2CustomSchemeRegistration> {
    STDMETHODIMP SchemeName(LPWSTR* v) override { *v = co_text(L"chromafilm"); return S_OK; }
    STDMETHODIMP TreatAsSecure(BOOL* v) override { *v = TRUE; return S_OK; }
    STDMETHODIMP SetTreatAsSecure(BOOL) override { return S_OK; }
    STDMETHODIMP GetAllowedOrigins(UINT32* n, LPWSTR** v) override { *n = 0; *v = nullptr; return S_OK; }
    STDMETHODIMP SetAllowedOrigins(UINT32, LPCWSTR*) override { return S_OK; }
    STDMETHODIMP HasAuthorityComponent(BOOL* v) override { *v = TRUE; return S_OK; }
    STDMETHODIMP SetHasAuthorityComponent(BOOL) override { return S_OK; }
};
struct Options : RuntimeClass<RuntimeClassFlags<ClassicCom>, ICoreWebView2EnvironmentOptions, ICoreWebView2EnvironmentOptions4> {
    STDMETHODIMP AdditionalBrowserArguments(LPWSTR* v) override { *v = nullptr; return S_OK; }
    STDMETHODIMP SetAdditionalBrowserArguments(LPCWSTR) override { return S_OK; }
    STDMETHODIMP Language(LPWSTR* v) override { *v = nullptr; return S_OK; }
    STDMETHODIMP SetLanguage(LPCWSTR) override { return S_OK; }
    STDMETHODIMP TargetCompatibleBrowserVersion(LPWSTR* v) override { *v = co_text(L"113.0.1774.44"); return S_OK; }
    STDMETHODIMP SetTargetCompatibleBrowserVersion(LPCWSTR) override { return S_OK; }
    STDMETHODIMP AllowSingleSignOnUsingOSPrimaryAccount(BOOL* v) override { *v = FALSE; return S_OK; }
    STDMETHODIMP SetAllowSingleSignOnUsingOSPrimaryAccount(BOOL) override { return S_OK; }
    STDMETHODIMP GetCustomSchemeRegistrations(UINT32* n, void*** v) override {
        *n = 1; *v = static_cast<void**>(CoTaskMemAlloc(sizeof(void*))); (*v)[0] = static_cast<ICoreWebView2CustomSchemeRegistration*>(Make<Scheme>().Detach()); return S_OK;
    }
    STDMETHODIMP SetCustomSchemeRegistrations(UINT32, void**) override { return S_OK; }
};
struct WebView::Core {
    ComPtr<ICoreWebView2Environment3> env; ComPtr<ICoreWebView2> view; ComPtr<ICoreWebView2CompositionController> mouse; ComPtr<ICoreWebView2Controller3> ctl; bool failed = false, tracking = false;
    void place() { RECT r; GetClientRect(shell.window, &r); if (ctl) { ctl->SetRasterizationScale(window_scale()); ctl->SetBounds(r); } comp->Commit(); }
};
void WebView::evaluateJavaScript_completionHandler(const id& js, std::function<void(id, id)> done) {
    if (!core || !core->view) { if (done) done(nullptr, S("no web view")); return; }
    core->view->ExecuteScript(wide(js->str).c_str(), callback<ICoreWebView2ExecuteScriptCompletedHandler>([done](HRESULT h, LPCWSTR r) {
        if (!done) return;
        id v = r ? NSJSONSerialization::JSONObjectWithData_options(make_data("[" + utf8(r) + "]"), 0)[0] : id();
        done(v, SUCCEEDED(h) ? id() : S("script failed"));
    }).Get());
}
static void serve(void* argsRaw) {
    ComPtr<ICoreWebView2WebResourceRequestedEventArgs> args(static_cast<ICoreWebView2WebResourceRequestedEventArgs*>(argsRaw)); ComPtr<ICoreWebView2WebResourceRequest> q; ComPtr<ICoreWebView2Deferral> wait;
    LPWSTR u = nullptr; args->Request(&q); q->Uri(&u); std::string uri = utf8(u); CoTaskMemFree(u); args->GetDeferral(&wait);
    WebRequest r; const std::string base = "chromafilm://app/";
    if (uri.starts_with(base)) uri.erase(0, base.size()); else uri = "\x01";
    uri = uri.substr(0, uri.find('#')); const size_t mark = uri.find('?'); r.path = uri.substr(0, mark); if (mark != uri.npos) r.query = uri.substr(mark + 1);
    r.reply = [args, wait](id data, const char* mime) {
        const std::wstring head = L"Content-Type: " + wide(mime ? mime : "text/plain") + L"\r\nCache-Control: no-store\r\nAccess-Control-Allow-Origin: *";
        dispatch_async(dispatch_get_main_queue(), [=] {
            ComPtr<ICoreWebView2WebResourceResponse> out; ComPtr<IStream> s;
            if (data) s.Attach(SHCreateMemStream(static_cast<const BYTE*>(data->bytes()), UINT(data->length())));
            if (shell.web.core->env && SUCCEEDED(shell.web.core->env->CreateWebResourceResponse(s.Get(), data ? 200 : 404, data ? L"OK" : L"Not Found", head.c_str(), &out))) args->SetResponse(out.Get());
            wait->Complete();
        });
    };
    shell.on.request(r);
}

// ---- Window ---------------------------------------------------------------------------
struct DropTarget : RuntimeClass<RuntimeClassFlags<ClassicCom>, IDropTarget> {
    static bool files(IDataObject* d) { FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; return d->QueryGetData(&f) == S_OK; }
    bool ok = false;
    STDMETHODIMP DragEnter(IDataObject* d, DWORD, POINTL, DWORD* e) override { ok = files(d); *e = ok ? DROPEFFECT_COPY : DROPEFFECT_NONE; if (ok) shell.on.hover(true); return S_OK; }
    STDMETHODIMP DragOver(DWORD, POINTL, DWORD* e) override { *e = ok ? DROPEFFECT_COPY : DROPEFFECT_NONE; return S_OK; }
    STDMETHODIMP DragLeave() override { if (ok) shell.on.hover(false); return S_OK; }
    STDMETHODIMP Drop(IDataObject* d, DWORD, POINTL, DWORD* e) override {
        shell.on.hover(false); *e = DROPEFFECT_NONE;
        FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; STGMEDIUM m{};
        if (FAILED(d->GetData(&f, &m))) return S_OK;
        id urls = arr({}); auto h = static_cast<HDROP>(m.hGlobal); const UINT n = DragQueryFileW(h, ~0u, nullptr, 0);
        for (UINT i = 0; i < n; ++i) { std::wstring p(DragQueryFileW(h, i, nullptr, 0) + 1, 0); DragQueryFileW(h, i, p.data(), UINT(p.size())); p.pop_back(); urls->addObject(nilObject.url(S(utf8(p)))); }
        ReleaseStgMedium(&m);
        if (n) { *e = DROPEFFECT_COPY; dispatch_async(dispatch_get_main_queue(), [=] { shell.on.dropped(urls); }); }
        return S_OK;
    }
};
enum { WM_KOMA_QUEUE = WM_APP + 1 };
static LRESULT CALLBACK window_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    auto* web = shell.web.core;
    switch (m) {
        case WM_KOMA_QUEUE: main_queue_drain(); return 0;
        case WM_CLOSE: shell.on.close(); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
        case WM_GETMINMAXINFO: { const double k = GetDpiForWindow(w) / 96.0; auto* i = reinterpret_cast<MINMAXINFO*>(lp); i->ptMinTrackSize = {LONG(1080 * k), LONG(700 * k)}; return 0; }
        case WM_SIZE: if (web && wp != SIZE_MINIMIZED) web->place(); if (web && web->ctl) web->ctl->SetIsVisible(wp != SIZE_MINIMIZED); return 0;
        case WM_MOVE: if (web && web->ctl) web->ctl->NotifyParentWindowPositionChanged(); return 0;
        case WM_DPICHANGED: { auto* r = reinterpret_cast<RECT*>(lp); SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); if (web) web->place(); if (shell.on.moved) shell.on.moved(); return 0; }
        case WM_EXITSIZEMOVE: case WM_DISPLAYCHANGE:
            if (shell.canvas.core) { if (m == WM_DISPLAYCHANGE) shell.canvas.core->cms.on_display_change(); shell.canvas.core->monitor(); } if (shell.on.moved) shell.on.moved(); break;
        case WM_SETFOCUS: if (web && web->ctl) web->ctl->MoveFocus(0); return 0;
        case WM_SETCURSOR: if (web && web->mouse && LOWORD(lp) == HTCLIENT) { HCURSOR c = nullptr; if (SUCCEEDED(web->mouse->Cursor(&c))) { SetCursor(c); return TRUE; } } break;
        case WM_MOUSELEAVE: if (web && web->mouse) { web->tracking = false; web->mouse->SendMouseInput(WM_MOUSELEAVE, 0, 0, POINT{}); } return 0;
        case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MBUTTONDBLCLK: case WM_XBUTTONDOWN: case WM_XBUTTONUP: case WM_XBUTTONDBLCLK: case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: {
            if (!web || !web->mouse) break;
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; UINT32 data = 0;
            if (m == WM_MOUSEWHEEL || m == WM_MOUSEHWHEEL) { ScreenToClient(w, &p); data = UINT32(GET_WHEEL_DELTA_WPARAM(wp)); }
            if (m >= WM_XBUTTONDOWN && m <= WM_XBUTTONDBLCLK) data = GET_XBUTTON_WPARAM(wp);
            if (m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN) { SetCapture(w); web->ctl->MoveFocus(0); }
            if ((m == WM_LBUTTONUP || m == WM_RBUTTONUP || m == WM_MBUTTONUP) && !(wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) ReleaseCapture();
            if (!web->tracking) { TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w}; TrackMouseEvent(&t); web->tracking = true; }
            web->mouse->SendMouseInput(INT32(m), INT32(GET_KEYSTATE_WPARAM(wp)), data, p);
            return 0;
        }
    }
    return DefWindowProcW(w, m, wp, lp);
}
void AppShell::setTitle(const id& t) { SetWindowTextW(window, (wide(t->str) + L" · Koma").c_str()); }

bool AppShell::create(const std::string& title, const std::string& dataFolder, const std::string& script, bool canvasEnabled, std::string& error) {
    WNDCLASSEXW c{sizeof c}; c.style = CS_DBLCLKS; c.lpfnWndProc = window_proc; c.hInstance = GetModuleHandleW(nullptr); c.hbrBackground = CreateSolidBrush(RGB(11, 12, 15)); c.lpszClassName = L"KomaWindow";
    c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(1)); c.hIconSm = c.hIcon; RegisterClassExW(&c);
    POINT cursor; GetCursorPos(&cursor); const HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY); MONITORINFO mi{sizeof mi}; GetMonitorInfoW(mon, &mi);
    window = CreateWindowExW(0, L"KomaWindow", wide(title).c_str(), WS_OVERLAPPEDWINDOW, mi.rcWork.left, mi.rcWork.top, 1440, 900, nullptr, nullptr, c.hInstance, nullptr);
    if (!window) { error = "window"; return false; }
    const double k = window_scale(); const int ww = std::min(int(1440 * k), int(mi.rcWork.right - mi.rcWork.left)), wh = std::min(int(900 * k), int(mi.rcWork.bottom - mi.rcWork.top));
    SetWindowPos(window, nullptr, mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - ww) / 2, mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - wh) / 2, ww, wh, SWP_NOZORDER);
    const BOOL dark = TRUE; const COLORREF caption = RGB(11, 12, 15); DwmSetWindowAttribute(window, 20, &dark, sizeof dark); DwmSetWindowAttribute(window, 35, &caption, sizeof caption);
    main_queue_attach(window, WM_KOMA_QUEUE);
    static const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    ComPtr<IDXGIDevice> dx;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2, D3D11_SDK_VERSION, &d3d, nullptr, &ctx)) &&
        FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2, D3D11_SDK_VERSION, &d3d, nullptr, &ctx))) { error = "Direct3D 11"; return false; }
    d3d.As(&dx);
    if (FAILED(DCompositionCreateDevice(dx.Get(), IID_PPV_ARGS(&comp))) || FAILED(comp->CreateTargetForHwnd(window, TRUE, &target))) { error = "DirectComposition"; return false; }
    comp->CreateVisual(&root); comp->CreateVisual(&canvasVisual); comp->CreateVisual(&webVisual); root->AddVisual(webVisual.Get(), TRUE, nullptr); target->SetRoot(root.Get());
    if (canvasEnabled) { auto* n = new MetalCanvas::Core; if (n->init()) { n->monitor(); canvas.core = n; } else delete n; }

    auto* core = web.core = new WebView::Core; bool done = false; std::string* why = &error;
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, wide(dataFolder).c_str(), Make<Options>().Get(), callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([=, this, &done](HRESULT h, void* p) {
        if (FAILED(h) || FAILED(static_cast<IUnknown*>(p)->QueryInterface(IID_PPV_ARGS(&core->env)))) { *why = "WebView2 environment"; done = true; return; }
        h = core->env->CreateCoreWebView2CompositionController(window, callback<ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler>([=, &done](HRESULT h, void* p) {
            if (FAILED(h) || FAILED(static_cast<IUnknown*>(p)->QueryInterface(IID_PPV_ARGS(&core->mouse))) || FAILED(core->mouse.As(&core->ctl))) *why = "WebView2 controller";
            done = true;
        }).Get());
        if (FAILED(h)) { *why = "WebView2 controller"; done = true; }
    }).Get());
    if (FAILED(hr)) { error = "WebView2 runtime"; return false; }
    MSG msg; while (!done && GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (!core->ctl) return false;
    ComPtr<ICoreWebView2Settings> set; ComPtr<ICoreWebView2Settings3> set3; INT64 t = 0;
    core->ctl->CoreWebView2(&core->view); core->view->Settings(&set);
    set->SetAreDevToolsEnabled(getenv("KOMA_DEVTOOLS") != nullptr); set->SetAreDefaultContextMenusEnabled(FALSE); set->SetIsStatusBarEnabled(FALSE); set->SetIsZoomControlEnabled(FALSE); set->SetIsBuiltInErrorPageEnabled(FALSE);
    if (SUCCEEDED(set.As(&set3))) set3->SetAreBrowserAcceleratorKeysEnabled(FALSE);
    core->ctl->SetShouldDetectMonitorScaleChanges(FALSE); core->ctl->SetBoundsMode(0); core->ctl->SetDefaultBackgroundColor({0, 0, 0, 0});
    core->mouse->SetRootVisualTarget(webVisual.Get());
    core->view->AddWebResourceRequestedFilter(L"chromafilm://*", 0);
    core->view->add_WebResourceRequested(callback<ICoreWebView2WebResourceRequestedEventHandler>([](void*, void* a) { serve(a); }).Get(), &t);
    core->view->add_WebMessageReceived(callback<ICoreWebView2WebMessageReceivedEventHandler>([](void*, void* a) {
        LPWSTR j = nullptr, from = nullptr; auto* args = static_cast<ICoreWebView2WebMessageReceivedEventArgs*>(a);
        args->Source(&from); const bool ours = from && !wcsncmp(from, L"chromafilm://app/", 17); CoTaskMemFree(from);
        if (!ours || FAILED(args->WebMessageAsJson(&j))) return;
        id body = NSJSONSerialization::JSONObjectWithData_options(make_data(utf8(j)), 0); CoTaskMemFree(j);
        dispatch_async(dispatch_get_main_queue(), [body] { shell.on.message(body); });     // dialogs must not run inside a browser callback
    }).Get(), &t);
    core->view->add_NavigationStarting(callback<ICoreWebView2NavigationStartingEventHandler>([](void*, void* a) {
        auto* n = static_cast<ICoreWebView2NavigationStartingEventArgs*>(a); LPWSTR u = nullptr; if (SUCCEEDED(n->Uri(&u)) && wcsncmp(u, L"chromafilm://app/", 17)) n->SetCancel(TRUE); CoTaskMemFree(u);
    }).Get(), &t);
    core->view->add_NewWindowRequested(callback<ICoreWebView2NewWindowRequestedEventHandler>([](void*, void* a) { static_cast<ICoreWebView2NewWindowRequestedEventArgs*>(a)->SetHandled(TRUE); }).Get(), &t);
    core->view->add_ProcessFailed(callback<ICoreWebView2ProcessFailedEventHandler>([](void*, void*) { dispatch_async(dispatch_get_main_queue(), [] { if (shell.web.core->view) shell.web.core->view->Reload(); }); }).Get(), &t);
    core->mouse->add_CursorChanged(callback<ICoreWebView2CursorChangedEventHandler>([](void*, void*) { HCURSOR c = nullptr; if (SUCCEEDED(shell.web.core->mouse->Cursor(&c))) SetCursor(c); }).Get(), &t);
    core->view->AddScriptToExecuteOnDocumentCreated(wide(script).c_str(), nullptr);
    core->place();
    RegisterDragDrop(window, Make<DropTarget>().Detach());
    ShowWindow(window, SW_SHOWNORMAL); UpdateWindow(window);
    return true;
}
void AppShell::load() { web.core->view->Navigate(L"chromafilm://app/index.html"); }
int AppShell::popup(const std::vector<std::pair<int, id>>& items) {
    HMENU m = CreatePopupMenu();
    for (auto& [n, t] : items) AppendMenuW(m, !n ? MF_SEPARATOR : n < 0 ? MF_STRING | MF_CHECKED : MF_STRING, UINT_PTR(std::abs(n)), n ? wide(t->str).c_str() : nullptr);
    POINT p; GetCursorPos(&p); SetForegroundWindow(window);
    const int hit = int(TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y, window, nullptr));
    DestroyMenu(m); return hit;
}
void AppShell::capture(const id& path, std::function<void(bool)> done) {
    ComPtr<IStream> s;
    if (FAILED(SHCreateStreamOnFileEx(wide(path->str).c_str(), STGM_CREATE | STGM_WRITE, 0, TRUE, nullptr, &s))) { done(false); return; }
    web.core->view->CapturePreview(0, s.Get(), callback<ICoreWebView2CapturePreviewCompletedHandler>([=](HRESULT h) { s->Commit(0); done(SUCCEEDED(h)); }).Get());
}
int shell_run() {
    MSG m; while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    if (shell.web.core && shell.web.core->ctl) shell.web.core->ctl->Close();
    return int(m.wParam);
}
