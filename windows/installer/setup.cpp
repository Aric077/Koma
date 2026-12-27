// Installer and uninstaller of Koma for Windows. One file, no dependencies: the program is packed behind this executable
// (see pack.py) with the compression that is part of Windows. Installs for the current user, so no administrator is needed.
//   Koma-Setup.exe [/S] [/D=folder] [/NODESKTOP]      uninstall.exe [/S]
#include <windows.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <compressapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <functional>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <wrl/client.h>
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

static const wchar_t* const kKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Koma";
static const wchar_t* const kLog = L"install.log";
static bool silent = false, english = false;
static const wchar_t* tr(const wchar_t* zh, const wchar_t* en) { return english ? en : zh; }
static std::wstring wide(const std::string& s) { std::wstring w(size_t(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0)), 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size())); return w; }
static std::string utf8(const std::wstring& w) { std::string s(size_t(WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr)), 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr); return s; }
static fs::path self() { std::wstring s(32768, 0); s.resize(GetModuleFileNameW(nullptr, s.data(), DWORD(s.size()))); return s; }
static fs::path known(REFKNOWNFOLDERID id) { PWSTR p = nullptr; fs::path r; if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) r = p; CoTaskMemFree(p); return r; }

struct Entry { fs::path name; uint64_t size = 0; std::string hash; struct Block { uint64_t at, packed, size; }; std::vector<Block> blocks; };
struct Package { std::wstring version; std::vector<Entry> files; uint64_t total = 0; };

// A name from the package or the log may only lead to a place inside the program folder.
static bool inside(const fs::path& p) { if (p.empty() || p.is_absolute() || p.has_root_name() || p.has_root_directory()) return false; for (auto& s : p) if (s == L".." || s == L"." || s.wstring().find(L':') != std::wstring::npos) return false; return true; }

static std::string sha256(const void* data, size_t n) {
    BYTE h[32]; if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, static_cast<PUCHAR>(const_cast<void*>(data)), ULONG(n), h, 32)) return {};
    std::string s; char b[3]; for (BYTE v : h) { snprintf(b, 3, "%02x", v); s += b; } return s;
}
// Last 24 bytes of the file: position and size of the list, "KOMAPKG1".
static bool read_package(Package& p) {
    std::ifstream f(self(), std::ios::binary); f.seekg(0, std::ios::end); const uint64_t end = uint64_t(f.tellg()); if (end < 24) return false;
    uint64_t at = 0, n = 0; char magic[8]; f.seekg(std::streamoff(end - 24)); f.read(reinterpret_cast<char*>(&at), 8); f.read(reinterpret_cast<char*>(&n), 8); f.read(magic, 8);
    if (!f || memcmp(magic, "KOMAPKG1", 8) || at > end || n > end - at) return false;
    std::string s(size_t(n), 0); f.seekg(std::streamoff(at)); f.read(s.data(), std::streamsize(n)); std::istringstream in(s); std::string line, word; std::getline(in, line); p.version = wide(line);
    while (std::getline(in, line)) {     // name \t hash \t size \t at,packed,size ...
        std::istringstream l(line); Entry e; std::getline(l, word, '\t'); e.name = wide(word); std::getline(l, e.hash, '\t'); l >> e.size;
        Entry::Block b; char c; uint64_t sum = 0; while (l >> b.at >> c >> b.packed >> c >> b.size) { if (b.at > end || b.packed > end - b.at || b.size > (1u << 26)) return false; sum += b.size; e.blocks.push_back(b); }
        if (!inside(e.name) || sum != e.size) return false; p.total += e.size; p.files.push_back(e);
    }
    return !p.files.empty();
}

static std::atomic<uint64_t> done{0}; static std::atomic<bool> stop{false};
static std::wstring failure;
static bool fail(const std::wstring& s) { if (failure.empty()) failure = s; return false; }
static bool extract(const Package& p, const fs::path& to) {
    struct Job { size_t file, block; }; std::vector<Job> jobs; std::vector<HANDLE> out(p.files.size(), INVALID_HANDLE_VALUE);
    bool ok = true; std::error_code e;
    for (size_t i = 0; i < p.files.size() && ok; ++i) {
        const fs::path f = to / p.files[i].name; fs::create_directories(f.parent_path(), e); out[i] = CreateFileW(f.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr); LARGE_INTEGER n; n.QuadPart = LONGLONG(p.files[i].size);
        ok = out[i] != INVALID_HANDLE_VALUE && SetFilePointerEx(out[i], n, nullptr, FILE_BEGIN) && SetEndOfFile(out[i]); for (size_t b = 0; b < p.files[i].blocks.size(); ++b) jobs.push_back({i, b});
    }
    std::atomic<size_t> next{0}; std::atomic<bool> good{ok}; std::vector<std::thread> team;
    auto work = [&] {
        DECOMPRESSOR_HANDLE d = nullptr; HANDLE in = CreateFileW(self().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &d) || in == INVALID_HANDLE_VALUE) { good = false; return; }
        std::vector<BYTE> a, b; for (size_t j; good && !stop && (j = next++) < jobs.size();) {
            const Entry& f = p.files[jobs[j].file]; const auto& k = f.blocks[jobs[j].block]; uint64_t at = 0; for (size_t i = 0; i < jobs[j].block; ++i) at += f.blocks[i].size;
            a.resize(size_t(k.packed)); b.resize(size_t(k.size)); DWORD n = 0; OVERLAPPED o{}; o.Offset = DWORD(k.at); o.OffsetHigh = DWORD(k.at >> 32); SIZE_T got = 0;
            if (!ReadFile(in, a.data(), DWORD(a.size()), &n, &o) || n != a.size() || !Decompress(d, a.data(), a.size(), b.data(), b.size(), &got) || got != b.size()) { good = false; break; }
            OVERLAPPED w{}; w.Offset = DWORD(at); w.OffsetHigh = DWORD(at >> 32); if (!WriteFile(out[jobs[j].file], b.data(), DWORD(b.size()), &n, &w) || n != b.size()) { good = false; break; }
            done += k.size;
        }
        CloseDecompressor(d); CloseHandle(in);
    };
    for (unsigned i = 0; ok && i < std::clamp(std::thread::hardware_concurrency(), 2u, 6u); ++i) team.emplace_back(work);
    for (auto& t : team) t.join();
    ok = good && !stop;
    for (size_t i = 0; i < out.size(); ++i) if (out[i] != INVALID_HANDLE_VALUE) {      // what is on the disk must be what was packed
        if (ok && p.files[i].size) { HANDLE m = CreateFileMappingW(out[i], nullptr, PAGE_READONLY, 0, 0, nullptr); void* v = m ? MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : nullptr; ok = v && sha256(v, size_t(p.files[i].size)) == p.files[i].hash; if (v) UnmapViewOfFile(v); if (m) CloseHandle(m); }
        CloseHandle(out[i]);
    }
    return ok || stop || fail(tr(L"无法写入文件。请检查磁盘空间，或重新获取安装包（文件可能不完整）。", L"The files could not be written. Check the free space, or download the installer again: it may be incomplete."));
}

static std::set<std::wstring> read_log(const fs::path& dir) { std::set<std::wstring> r; std::ifstream f(dir / kLog, std::ios::binary); std::string s; bool first = true; while (std::getline(f, s)) { if (!s.empty() && s.back() == '\r') s.pop_back(); if (first) { first = false; if (s != "Koma for Windows") return {}; continue; } const fs::path p = wide(s); if (inside(p)) r.insert(p.wstring()); } return r; }
static bool in_use(const fs::path& dir) { for (auto* n : {L"Koma.exe", L"koma-raw.exe"}) { HANDLE h = CreateFileW((dir / n).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr); if (h == INVALID_HANDLE_VALUE) { const DWORD e = GetLastError(); if (e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED) return true; } else CloseHandle(h); } return false; }
// Removes the listed files and the folders they leave empty. Anything else in the folder stays.
static void remove_files(const fs::path& dir, const std::set<std::wstring>& names) {
    std::error_code e; std::set<std::wstring> folders; for (auto& n : names) { fs::remove(dir / n, e); for (fs::path p = fs::path(n).parent_path(); !p.empty(); p = p.parent_path()) folders.insert(p.wstring()); }
    for (auto i = folders.rbegin(); i != folders.rend(); ++i) RemoveDirectoryW((dir / *i).c_str());
}

static fs::path shortcut(bool desktop) { return known(desktop ? FOLDERID_Desktop : FOLDERID_Programs) / L"Koma.lnk"; }
static std::wstring link_target(const fs::path& link) { ComPtr<IShellLinkW> l; ComPtr<IPersistFile> f; wchar_t t[1024]{}; if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l))) && SUCCEEDED(l.As(&f)) && SUCCEEDED(f->Load(link.c_str(), STGM_READ))) l->GetPath(t, 1024, nullptr, SLGP_RAWPATH); return t; }
static void create_link(const fs::path& link, const fs::path& exe) {
    ComPtr<IShellLinkW> l; ComPtr<IPersistFile> f; if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l)))) return;
    l->SetPath(exe.c_str()); l->SetWorkingDirectory(exe.parent_path().c_str()); l->SetDescription(tr(L"Koma 物理胶片暗房", L"Koma film darkroom")); if (SUCCEEDED(l.As(&f))) f->Save(link.c_str(), TRUE);
}
static void remove_link(const fs::path& link, const fs::path& dir) { if (PathIsPrefixW(dir.c_str(), link_target(link).c_str())) DeleteFileW(link.c_str()); }
static void set(HKEY k, const wchar_t* n, const std::wstring& v) { RegSetValueExW(k, n, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()), DWORD((v.size() + 1) * 2)); }
static void set(HKEY k, const wchar_t* n, DWORD v) { RegSetValueExW(k, n, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), 4); }
static std::wstring installed_folder() { wchar_t s[1024]{}; DWORD n = sizeof s; return RegGetValueW(HKEY_CURRENT_USER, kKey, L"InstallLocation", RRF_RT_REG_SZ, nullptr, s, &n) ? L"" : s; }
static bool webview2() {
    for (auto& [root, key] : {std::pair{HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"}, std::pair{HKEY_CURRENT_USER, L"Software\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"}}) { wchar_t v[64]{}; DWORD n = sizeof v; if (!RegGetValueW(root, key, L"pv", RRF_RT_REG_SZ, nullptr, v, &n) && v[0] && wcscmp(v, L"0.0.0.0")) return true; }
    return false;
}

static bool install(const Package& p, const fs::path& dir, bool desktop) {
    std::error_code e; fs::create_directories(dir, e); if (e) return fail(tr(L"无法在这里建立文件夹。请换一个位置。", L"The folder cannot be created here. Please choose another place."));
    ULARGE_INTEGER room{}; if (GetDiskFreeSpaceExW(dir.c_str(), &room, nullptr, nullptr) && room.QuadPart < p.total + (100u << 20)) return fail(tr(L"磁盘空间不足。", L"There is not enough free space."));
    if (in_use(dir)) return fail(tr(L"Koma 正在运行。请先关闭它（也包括通过 Claude Code 或 Codex 启动的），再安装。", L"Koma is running. Please close it first, also when Claude Code or Codex started it."));
    // Unpack beside the old version first, so a failure or a cancel leaves it as it was.
    const auto old = read_log(dir); const fs::path stage = dir / L".koma-new"; std::set<std::wstring> now; for (auto& f : p.files) now.insert(fs::path(f.name).make_preferred().wstring());
    auto drop = [&] { remove_files(stage, now); RemoveDirectoryW(stage.c_str()); };
    if (!extract(p, stage) || stop) { drop(); if (old.empty()) RemoveDirectoryW(dir.c_str()); return false; }
    { std::ofstream l(dir / kLog, std::ios::binary); l << "Koma for Windows\r\n"; auto all = now; all.insert(old.begin(), old.end()); for (auto& n : all) l << utf8(n) << "\r\n"; if (!l.flush()) { drop(); return fail(tr(L"目标文件夹不可写。", L"The folder cannot be written.")); } }
    for (auto& n : now) { fs::create_directories((dir / n).parent_path(), e); if (!MoveFileExW((stage / n).c_str(), (dir / n).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { drop(); return fail(tr(L"无法替换旧文件。请关闭 Koma 后重新运行安装程序。", L"An old file could not be replaced. Close Koma and run the installer again.")); } }
    drop(); std::set<std::wstring> gone; for (auto& n : old) if (!now.contains(n)) gone.insert(n); remove_files(dir, gone);
    { std::ofstream l(dir / kLog, std::ios::binary); l << "Koma for Windows\r\n"; for (auto& n : now) l << utf8(n) << "\r\n"; }
    const fs::path exe = dir / L"Koma.exe"; create_link(shortcut(false), exe); if (desktop) create_link(shortcut(true), exe);
    HKEY k; if (!RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr)) {
        set(k, L"DisplayName", L"Koma"); set(k, L"DisplayVersion", p.version); set(k, L"Publisher", L"Koma (Windows port)"); set(k, L"InstallLocation", dir.wstring()); set(k, L"DisplayIcon", exe.wstring());
        set(k, L"UninstallString", L"\"" + (dir / L"uninstall.exe").wstring() + L"\""); set(k, L"QuietUninstallString", L"\"" + (dir / L"uninstall.exe").wstring() + L"\" /S"); set(k, L"EstimatedSize", DWORD(p.total >> 10)); set(k, L"NoModify", 1); set(k, L"NoRepair", 1); RegCloseKey(k);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr); return true;
}

static int ask(const wchar_t* title, const std::wstring& text, std::vector<TASKDIALOG_BUTTON> buttons, bool* check = nullptr, const wchar_t* checkText = nullptr, PCWSTR icon = nullptr) {
    if (silent) return 0; TASKDIALOGCONFIG c{sizeof c}; c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | (check && *check ? TDF_VERIFICATION_FLAG_CHECKED : 0); c.pszWindowTitle = L"Koma"; c.pszMainInstruction = title; c.pszContent = text.c_str(); c.cButtons = UINT(buttons.size()); c.pButtons = buttons.data(); c.pszVerificationText = checkText;
    if (icon) c.pszMainIcon = icon; else { c.dwFlags |= TDF_USE_HICON_MAIN; c.hMainIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1)); }
    int b = 0; BOOL v = FALSE; TaskDialogIndirect(&c, &b, nullptr, &v); if (check) *check = v; return b;
}
static bool with_progress(uint64_t total, const std::function<bool()>& job) {
    if (silent) return job();
    static std::atomic<int> state; state = 0; static uint64_t all; all = std::max<uint64_t>(total, 1); std::thread t([&] { state = job() ? 1 : 2; });
    TASKDIALOGCONFIG c{sizeof c}; c.dwFlags = TDF_SHOW_PROGRESS_BAR | TDF_CALLBACK_TIMER | TDF_USE_HICON_MAIN; c.dwCommonButtons = TDCBF_CANCEL_BUTTON; c.pszWindowTitle = L"Koma"; c.pszMainInstruction = tr(L"正在安装 Koma…", L"Installing Koma…"); c.pszContent = tr(L"正在解压并校验文件。", L"Unpacking and checking the files."); c.hMainIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    c.pfCallback = [](HWND w, UINT m, WPARAM b, LPARAM, LONG_PTR) -> HRESULT {
        if (m == TDN_TIMER) { SendMessageW(w, TDM_SET_PROGRESS_BAR_POS, WPARAM(done * 100 / all), 0); if (state) { EndDialog(w, IDOK); SendMessageW(w, TDM_CLICK_BUTTON, IDCANCEL, 0); } }
        if (m == TDN_BUTTON_CLICKED && b == IDCANCEL) { if (state) return S_OK; stop = true; return S_FALSE; }
        return S_OK; };
    TaskDialogIndirect(&c, nullptr, nullptr, nullptr); t.join(); return state == 1;
}

static int uninstall(const fs::path& dir) {
    const auto names = read_log(dir); if (names.empty()) { ask(tr(L"没有找到安装记录", L"No installation record was found"), tr(L"为避免误删，没有删除任何文件。", L"Nothing was removed."), {{IDOK, tr(L"关闭", L"Close")}}, nullptr, nullptr, TD_WARNING_ICON); return 2; }
    if (!silent && ask(tr(L"卸载 Koma？", L"Remove Koma?"), std::wstring(tr(L"只删除程序文件和快捷方式。\n您的图库、调色记录和预设会保留在：\n", L"Only the program and its shortcuts are removed.\nYour catalog, edits and presets stay in:\n")) + (known(FOLDERID_RoamingAppData) / L"Koma").wstring(), {{100, tr(L"卸载", L"Remove")}, {IDCANCEL, tr(L"取消", L"Cancel")}}) != 100) return 1;
    while (in_use(dir)) if (silent || ask(tr(L"Koma 正在运行", L"Koma is running"), tr(L"请先关闭 Koma，再点“重试”。", L"Close Koma, then choose Retry."), {{100, tr(L"重试", L"Retry")}, {IDCANCEL, tr(L"取消", L"Cancel")}}, nullptr, nullptr, TD_WARNING_ICON) != 100) return 3;
    remove_link(shortcut(false), dir); remove_link(shortcut(true), dir); if (_wcsicmp(installed_folder().c_str(), dir.c_str()) == 0) RegDeleteKeyW(HKEY_CURRENT_USER, kKey);
    std::error_code e; remove_files(dir, names); fs::remove(dir / kLog, e); RemoveDirectoryW(dir.c_str());
    ask(tr(L"Koma 已卸载", L"Koma was removed"), L"", {{IDOK, tr(L"完成", L"Finish")}}); return 0;
}
static void start(std::wstring line, bool hidden = false) { STARTUPINFOW s{sizeof s}; PROCESS_INFORMATION p; if (CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, hidden ? CREATE_NO_WINDOW : 0, nullptr, known(FOLDERID_Windows).c_str(), &s, &p)) { CloseHandle(p.hThread); CloseHandle(p.hProcess); } }

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    english = PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_CHINESE; if (const wchar_t* l = _wgetenv(L"KOMA_LANG"); l && *l) english = !_wcsnicmp(l, L"en", 2);
    (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int n = 0; LPWSTR* v = CommandLineToArgvW(GetCommandLineW(), &n); bool desktop = true; fs::path dir, from; DWORD parent = 0;
    for (int i = 1; i < n; ++i) { std::wstring a = v[i]; if (!_wcsicmp(a.c_str(), L"/S")) silent = true; else if (!_wcsicmp(a.c_str(), L"/NODESKTOP")) desktop = false; else if (!_wcsnicmp(a.c_str(), L"/D=", 3)) dir = a.substr(3); else if (a == L"/from" && i + 2 < n) { from = v[i + 1]; parent = _wtoi(v[i + 2]); i += 2; } }

    Package p; if (!read_package(p)) {
        // No program inside: this is uninstall.exe. A copy does the work, because a running file cannot be deleted.
        if (from.empty()) {
            wchar_t t[MAX_PATH]; GetTempPathW(MAX_PATH, t); const fs::path copy = fs::path(t) / (L"koma-uninstall-" + std::to_wstring(GetCurrentProcessId()) + L".exe");
            if (_wcsicmp(self().filename().c_str(), L"uninstall.exe") || !CopyFileW(self().c_str(), copy.c_str(), FALSE)) { ask(tr(L"安装包不完整", L"The installer is incomplete"), tr(L"请重新获取安装包。", L"Please download it again."), {{IDOK, tr(L"关闭", L"Close")}}, nullptr, nullptr, TD_ERROR_ICON); return 2; }
            start(L"\"" + copy.wstring() + L"\" /from \"" + self().parent_path().wstring() + L"\" " + std::to_wstring(GetCurrentProcessId()) + (silent ? L" /S" : L"")); return 0;
        }
        if (HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, parent)) { WaitForSingleObject(h, 10000); CloseHandle(h); }
        const int code = uninstall(from); start(L"cmd.exe /d /c ping -n 3 127.0.0.1 >nul & del \"" + self().wstring() + L"\"", true); return code;
    }

    const std::wstring before = installed_folder(); if (dir.empty()) dir = before.empty() ? known(FOLDERID_LocalAppData) / L"Programs" / L"Koma" : fs::path(before);
    if (!dir.is_absolute()) return 2;
    while (!silent) {
        const std::wstring text = std::wstring(tr(L"安装位置：\n", L"Folder:\n")) + dir.wstring() + tr(L"\n\n需要约 ", L"\n\nNeeds about ") + std::to_wstring(p.total >> 20) + tr(L" MB，只为当前用户安装，不需要管理员权限。\n已有的图库和调色记录不会改动。", L" MB. Installed for you only, no administrator needed.\nYour catalog and edits are not touched.");
        const int b = ask((std::wstring(before.empty() ? tr(L"安装 Koma ", L"Install Koma ") : tr(L"更新到 Koma ", L"Update to Koma ")) + p.version).c_str(), text, {{100, before.empty() ? tr(L"安装", L"Install") : tr(L"更新", L"Update")}, {101, tr(L"更改位置…", L"Change…")}, {IDCANCEL, tr(L"取消", L"Cancel")}}, &desktop, tr(L"在桌面放一个快捷方式", L"Add a shortcut to the desktop"));
        if (b == 100) break; if (b != 101) return 1;
        ComPtr<IFileOpenDialog> d; ComPtr<IShellItem> r; PWSTR s = nullptr; if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) continue; d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        if (SUCCEEDED(d->Show(nullptr)) && SUCCEEDED(d->GetResult(&r)) && SUCCEEDED(r->GetDisplayName(SIGDN_FILESYSPATH, &s))) { dir = s; CoTaskMemFree(s); std::error_code e; if (_wcsicmp(dir.filename().c_str(), L"Koma") && read_log(dir).empty()) dir /= L"Koma"; }
    }
    { std::error_code e; if (read_log(dir).empty() && fs::exists(dir, e) && !fs::is_empty(dir, e)) dir /= L"Koma"; }      // never mix with files of others
    if (!with_progress(p.total, [&] { return install(p, dir, desktop); })) { if (!stop) ask(tr(L"没有安装成功", L"Koma was not installed"), failure, {{IDOK, tr(L"关闭", L"Close")}}, nullptr, nullptr, TD_ERROR_ICON); return stop ? 1 : 3; }
    if (silent) return 0;
    if (!webview2()) { if (ask(tr(L"还需要 WebView2 运行时", L"The WebView2 Runtime is missing"), tr(L"Koma 的界面需要微软的 WebView2 运行时，这台电脑上没有找到。\n安装后就可以打开 Koma。", L"The interface of Koma needs the WebView2 Runtime from Microsoft, which was not found on this PC."), {{100, tr(L"打开微软下载页", L"Open the Microsoft page")}, {IDCANCEL, tr(L"稍后", L"Later")}}, nullptr, nullptr, TD_WARNING_ICON) == 100) ShellExecuteW(nullptr, L"open", L"https://developer.microsoft.com/microsoft-edge/webview2/", nullptr, nullptr, SW_SHOW); return 0; }
    if (ask(tr(L"Koma 已安装", L"Koma is installed"), tr(L"可以从开始菜单打开。", L"Open it from the Start menu."), {{100, tr(L"启动 Koma", L"Start Koma")}, {IDCANCEL, tr(L"完成", L"Finish")}}) == 100) start(L"\"" + (dir / L"Koma.exe").wstring() + L"\"");
    return 0;
}
