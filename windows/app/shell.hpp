// The Windows side of the AppKit, WebKit and MetalKit pieces the translated sources call.
#pragma once
#include "foundation.hpp"

using NSModalResponse = int;
using ModalHandler = std::function<void(int)>;
enum { NSModalResponseCancel = 0, NSModalResponseOK = 1, NSAlertFirstButtonReturn = 1000, NSAlertSecondButtonReturn, NSAlertThirdButtonReturn };
extern const id UTTypeImage, UTTypeRAWImage, UTTypeFolder, UTTypeJPEG, UTTypePNG, UTTypeTIFF;
struct UTType { static id typeWithFilenameExtension(const id& e) { return e; } };

// Dialog objects live until exit: a handful per session, and handlers keep pointers to them.
struct NSPopUpButton {
    std::vector<id> titles; int selected = 0;
    static NSPopUpButton* alloc() { return new NSPopUpButton; }
    NSPopUpButton* initWithFrame_pullsDown(NSRect, bool) { return this; }
    void addItemWithTitle(const id& t) { titles.push_back(t); }
    void selectItemAtIndex(size_t i) { selected = i < titles.size() ? int(i) : 0; }
    int indexOfSelectedItem() const { return titles.empty() ? -1 : selected; }
};
struct NSAlert {
    id messageText, informativeText, details; NSPopUpButton* accessoryView = nullptr; std::vector<id> buttons;
    static NSAlert* new_() { return new NSAlert; }
    void addButtonWithTitle(const id& t) { buttons.push_back(t); }
    int runModal();
    void beginSheetModalForWindow_completionHandler(HWND, ModalHandler done);
};
struct KomaOutputView;
struct NSSavePanel {
    id title, message, prompt, nameFieldStringValue, directoryURL, allowedContentTypes, URL, URLs;
    bool canChooseFiles = true, canChooseDirectories = false, canCreateDirectories = false, allowsMultipleSelection = false, accessoryViewDisclosed = false, treatsFilePackagesAsDirectories = false, save = true;
    KomaOutputView* accessoryView = nullptr;
    static NSSavePanel* savePanel() { return new NSSavePanel; }
    int runModal();
    void beginSheetModalForWindow_completionHandler(HWND, ModalHandler done);
};
struct NSOpenPanel : NSSavePanel { static NSOpenPanel* openPanel() { auto p = new NSOpenPanel; p->save = false; return p; } };
// Format, colour space, size and metadata controls inside the file dialog.
struct KomaOutputView {
    CGSize extent; id chosen; int format = 0;
    static KomaOutputView* alloc() { return new KomaOutputView; }
    KomaOutputView* initWithPanel(NSSavePanel*) { return this; }
    id settings() const { return chosen; }
    id tagName() const { static const char* t[] = {"jpg", "png", "tiff16", "heic"}; return S(t[format]); }
    id fileExtension() const { static const char* t[] = {"jpg", "png", "tif", "heic"}; return S(t[format]); }
};
struct NSWorkspace { static NSWorkspace* sharedWorkspace() { static NSWorkspace w; return &w; } void activateFileViewerSelectingURLs(const id& urls); };

struct WebRequest { std::string path, query; std::function<void(id data, const char* mime)> reply; };   // reply on any thread
struct WebView {
    struct Core; Core* core = nullptr;
    void evaluateJavaScript_completionHandler(const id& js, std::function<void(id value, id error)> done);
    // The arguments become the parameters of a function whose body is `js`; the values travel as JSON.
    void callAsyncJavaScript_arguments_inFrame_inContentWorld_completionHandler(const id& js, const id& arguments, std::nullptr_t, int, std::function<void(id value, id error)> done) {
        std::string names, values; for (auto& [k, v] : arguments->map) { const std::string list = NSJSONSerialization::dataWithJSONObject_options(arr({v}), 0)->str; names += (names.empty() ? "" : ",") + k; values += (values.empty() ? "" : ",") + list.substr(1, list.size() - 2); }
        evaluateJavaScript_completionHandler(S("((" + names + ")=>{" + js->str + "})(" + values + ")"), std::move(done));
    }
};
// Messages to a controller whose window has moved on go nowhere, as with nil.
struct WebViewRef { WebView* p = nullptr; WebView* operator->() const { static WebView none; return p ? p : &none; } operator WebView*() const { return p; } };
using WKWebView = WebView;

struct MetalCanvas {
    bool edrEnabled = false, compareEnabled = false; float splitRatio = .5f, zoomScale = 1; CGPoint panOffset;
    void uploadRGBAFloat32Buffer_width_height_isCompare(const float* rgba, uint32_t w, uint32_t h, bool compare);
    bool hasImage() const;
    void present(const NSRect* css);          // null hides it
    struct Core; Core* core = nullptr;
};

struct ShellEvents {
    std::function<void(id body)> message;
    std::function<void(const WebRequest&)> request;
    std::function<void(id urls)> dropped;
    std::function<void(bool)> hover;
    std::function<void()> close;              // the user asked to close the window
    std::function<void()> moved;              // size, monitor or colour settings changed
};
struct AppShell {
    HWND window = nullptr; WebView web; MetalCanvas canvas; ShellEvents on;
    bool create(const std::string& title, const std::string& dataFolder, const std::string& script, bool canvasEnabled, std::string& error);
    void load();
    void setTitle(const id& t);
    int popup(const std::vector<std::pair<int, id>>& items);   // 0 separator; a negative number starts a checked item
    void capture(const id& path, std::function<void(bool)> done);
};
extern AppShell shell;
int shell_run();
void koma_message(const id& title, const id& text);
