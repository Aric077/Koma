// KomaEditorIPC.hpp for Windows: one named pipe per copy of the program, open only to the same Windows account.
// Not reachable over the network. Each message is its length in 4 bytes followed by JSON.
#pragma once
#include "KomaAgentProtocol.hpp"
#include <aclapi.h>
#include <sddl.h>

namespace KomaEditor {
using namespace KomaAgent;
using Reply = std::function<void(id)>;
using Handler = std::function<void(id, Reply)>;

struct Handle { HANDLE h = nullptr; Handle(HANDLE v = nullptr) : h(v == INVALID_HANDLE_VALUE ? nullptr : v) {} Handle(const Handle&) = delete; ~Handle() { if (h) CloseHandle(h); } };
static std::string account() {
    Handle token; if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.h)) return {};
    char buffer[256]; DWORD n = 0; LPSTR text = nullptr;
    if (!GetTokenInformation(token.h, TokenUser, buffer, sizeof buffer, &n) || !ConvertSidToStringSidA(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &text)) return {};
    std::string s = text; LocalFree(text); return s;
}
static std::wstring pipeName() {
    std::string p = NSBundle::mainBundle()->executablePath()->lowercaseString()->str + "|" + account(); uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : p) hash = (hash ^ c) * 1099511628211ull;
    wchar_t name[64]; swprintf(name, 64, L"\\\\.\\pipe\\koma-%016llx", hash); return name;
}
struct Channel {
    HANDLE pipe; Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)}; ULONGLONG until; HANDLE stop = nullptr;
    Channel(HANDLE p, int seconds, HANDLE s = nullptr) : pipe(p), until(GetTickCount64() + seconds * 1000ull), stop(s) {}
    bool move(void* p, size_t n, bool write) {
        for (auto* q = static_cast<char*>(p); n;) {
            OVERLAPPED o{}; o.hEvent = event.h; ResetEvent(event.h); DWORD done = 0; const DWORD part = DWORD(std::min<size_t>(n, 1 << 20));
            if (!(write ? WriteFile(pipe, q, part, nullptr, &o) : ReadFile(pipe, q, part, nullptr, &o)) && GetLastError() != ERROR_IO_PENDING) return false;
            const ULONGLONG now = GetTickCount64(); HANDLE both[] = {event.h, stop};
            if (WaitForMultipleObjects(stop ? 2 : 1, both, FALSE, until > now ? DWORD(until - now) : 0) != WAIT_OBJECT_0) { CancelIoEx(pipe, &o); GetOverlappedResult(pipe, &o, &done, TRUE); return false; }
            if (!GetOverlappedResult(pipe, &o, &done, FALSE) || !done) return false;
            q += done; n -= done;
        }
        return true;
    }
    bool send(const id& value) {
        id d = NSJSONSerialization::dataWithJSONObject_options(value, 0); if (!d || d->str.size() > UINT32_MAX) return false;
        uint32_t n = uint32_t(d->str.size()); return move(&n, 4, true) && move(d->str.data(), n, true);
    }
    id receive(size_t limit) {
        uint32_t n = 0; if (!move(&n, 4, false) || n > limit) return nullptr;
        std::string s(n, 0); if (!move(s.data(), n, false)) return nullptr;
        id v = NSJSONSerialization::JSONObjectWithData_options(make_data(std::move(s)), 0); return v->is(cls_NSDictionary) ? v : id();
    }
};
// Another account could have taken the name first: only a pipe owned by this account is used.
static bool mine(HANDLE pipe) {
    PSID owner = nullptr; PSECURITY_DESCRIPTOR sd = nullptr; LPSTR text = nullptr;
    if (GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &sd)) return false;
    const bool ok = ConvertSidToStringSidA(owner, &text) && !account().empty() && account() == text; LocalFree(text); LocalFree(sd); return ok;
}
static id request(id name, id arguments) {
    HANDLE raw = INVALID_HANDLE_VALUE; const std::wstring where = pipeName();
    for (int i = 0; i < 20; ++i) {
        raw = CreateFileW(where.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (raw != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY) break;
        WaitNamedPipeW(where.c_str(), 5000);
    }
    Handle pipe(raw);
    if (!pipe.h || !mine(pipe.h)) return failure(S("editor_offline"), S("Open this Koma app and enable ☰ → 允许 Agent 控制编辑窗口."));
    Channel c(pipe.h, 90);
    id reply = c.send(dict({{S("name"), name}, {S("arguments"), arguments}})) ? c.receive(96 << 20) : id();
    return reply ? reply : failure(S("editor_disconnected"), S("Read editor state before retrying. The last action may have completed."));
}

struct Listener { Handle stop{CreateEventW(nullptr, TRUE, FALSE, nullptr)}; std::thread worker; ~Listener() { SetEvent(stop.h); if (worker.joinable()) worker.join(); } };
static std::shared_ptr<Listener> listenForEditor(Handler handler) {
    PSECURITY_DESCRIPTOR sd = nullptr; const std::string sid = account(), rule = "O:" + sid + "D:P(A;;GA;;;" + sid + ")";
    if (sid.empty() || !ConvertStringSecurityDescriptorToSecurityDescriptorA(rule.c_str(), SDDL_REVISION_1, &sd, nullptr)) return nullptr;
    SECURITY_ATTRIBUTES only{sizeof only, sd, FALSE};
    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 10 && pipe == INVALID_HANDLE_VALUE; ++i) {   // a listener that was just ended needs a moment
        if (i) Sleep(50);
        pipe = CreateNamedPipeW(pipeName().c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, &only);
    }
    LocalFree(sd); if (pipe == INVALID_HANDLE_VALUE) return nullptr;
    auto l = std::make_shared<Listener>();
    l->worker = std::thread([pipe, handler, stop = l->stop.h] {
        Handle own(pipe), event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        while (WaitForSingleObject(stop, 0) == WAIT_TIMEOUT) {
            OVERLAPPED o{}; o.hEvent = event.h; ResetEvent(event.h); DWORD n = 0; HANDLE both[] = {event.h, stop};
            if (!ConnectNamedPipe(pipe, &o)) {
                const DWORD e = GetLastError();
                if (e == ERROR_IO_PENDING) { if (WaitForMultipleObjects(2, both, FALSE, INFINITE) != WAIT_OBJECT_0) { CancelIoEx(pipe, &o); GetOverlappedResult(pipe, &o, &n, TRUE); break; } }
                else if (e != ERROR_PIPE_CONNECTED) { DisconnectNamedPipe(pipe); Sleep(50); continue; }
            }
            if (id call = Channel(pipe, 5, stop).receive(1 << 20)) {
                struct Wait { std::mutex m; std::condition_variable c; id result; bool done = false; }; auto w = std::make_shared<Wait>();
                handler(call, [w](id r) { { std::lock_guard g(w->m); w->result = r; w->done = true; } w->c.notify_one(); });
                bool ready = false;
                for (int i = 0; i < 800 && !ready && WaitForSingleObject(stop, 0) == WAIT_TIMEOUT; ++i) { std::unique_lock g(w->m); ready = w->c.wait_for(g, std::chrono::milliseconds(100), [&] { return w->done; }); }
                // Wait for the client to close its end, so that nothing sent is lost.
                if (ready) { Channel c(pipe, 30, stop); char rest; if (c.send(w->result)) c.move(&rest, 1, false); }
            }
            DisconnectNamedPipe(pipe);
        }
    });
    return l;
}
} // namespace KomaEditor
using dispatch_source_t = std::shared_ptr<KomaEditor::Listener>;
// The listener may be ended from the main queue while a call waits for that queue, so it is joined elsewhere.
static void dispatch_source_cancel(dispatch_source_t s) { SetEvent(s->stop.h); std::thread([s] {}).detach(); }
