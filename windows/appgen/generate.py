"""Generate the C++ form of the original app sources. Usage: generate.py app/src outdir"""
import os, sys
sys.path.insert(0, os.path.dirname(__file__))
from objc2cpp import translate

SRC, OUT = sys.argv[1], sys.argv[2]

def cut(name, start, end, new=""):
    """A patch that replaces everything from `start` up to, not including, `end`."""
    s = open(os.path.join(SRC, name), encoding="utf-8").read().replace("\r\n", "\n")
    a = s.index(start); return s[a:s.index(end, a + 1)], new

LATER = "此功能将在 Windows 版的后续阶段提供。"
FILES = {
    "KomaRaw.hpp": dict(drop=["koma_raw_semaphore", "koma_raw_ex", "koma_raw"]),
    "KomaPhoto.hpp": dict(drop=["read", "write"], patches=[
        ("template<typename T> using Pixel=T __attribute__((ext_vector_type(4)));\n", ""),
    ]),
    "KomaRaster.hpp": dict(drop=["pack_selection", "unpack_selection"]),
    "KomaMasks.hpp": {},
    "KomaCatalog.hpp": dict(patches=[
        ("!scanner.isAtEnd", "!scanner->atEnd()"),
        # Windows paths start with a drive letter or a UNC prefix. Mac paths stay valid so old catalogs can be restored.
        ("path NOT LIKE '/%'", "(path NOT LIKE '/%' AND path NOT LIKE '_:%' AND path NOT LIKE '\\\\\\\\%')"),
    ]),
    "KomaPresets.hpp": {},
    "KomaLensDB.hpp": {},
    "KomaExport.hpp": dict(drop=["ExportDestination", "copy_export_exclusive", "publish_export", "ExportWriter"]),
    "KomaImageCodec.hpp": dict(drop=["encode_float_srgb_to_jpeg", "encode_cgimage_to_jpeg", "create_cgimage_from_srgb_float",
        "create_matted_cgimage", "build_export_metadata", "encode_hdr_gain_map_data", "save_cgimage_to_url", "raw_preview"], patches=[
        # one encoder for all previews
        ("""    CGColorSpaceRef cs = CGColorSpaceCreateWithName(wideGamut ? kCGColorSpaceDisplayP3 : kCGColorSpaceSRGB);
    CGDataProviderRef prov = CGDataProviderCreateWithData(nullptr, mapped?mapped.get():bytes.data(), size_t(w)*h*4, nullptr);
    CGImageRef cg = CGImageCreate(w, h, 8, 32, w * 4, cs,
                                  kCGBitmapByteOrderDefault | kCGImageAlphaNoneSkipLast,
                                  prov, nullptr, false, kCGRenderingIntentDefault);
    NSMutableData* out = [NSMutableData data];
    CGImageDestinationRef dst = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)out,
                                                                 (__bridge CFStringRef)UTTypeJPEG.identifier,
                                                                 1, nullptr);
    if (dst && cg) {
        NSDictionary* opts = @{(__bridge NSString*)kCGImageDestinationLossyCompressionQuality: @(quality)};
        CGImageDestinationAddImage(dst, cg, (__bridge CFDictionaryRef)opts);
        CGImageDestinationFinalize(dst);
    }
    if (dst) CFRelease(dst);
    if (cg) CGImageRelease(cg);
    CGDataProviderRelease(prov);
    CGColorSpaceRelease(cs);
    return out;
}

static NSData* encode_cgimage""", """    return encode_rgba8_jpeg(mapped?mapped.get():bytes.data(), w, h, quality, wideGamut ? kCGColorSpaceDisplayP3 : kCGColorSpaceSRGB);
}

static NSData* encode_cgimage"""),
        ("CFStringRef colorSpaceName = kCGColorSpaceSRGB) {\n    if (outInset)", "CFStringRef colorSpaceName) {\n    if (outInset)"),
        ("const auto* bytes=reinterpret_cast<const unsigned char*>(&g);", "const auto* bytes=reinterpret_cast<const unsigned char*>(static_cast<const CFGradingOptions*>(&g));"),
    ]),
    "KomaOutput.hpp": dict(drop=["cgColorSpaceName", "spaceName", "colorSpaceMatches", "convert", "isEnglishUI", "lastOutputChoice"],
        skip=["label_x_y_width", "popup_y_width", "field_x", "initWithPanel", "tagName", "fileExtension", "setExtent", "currentOptions",
              "changed", "validateDimensions", "controlTextDidChange", "panel_validateURL_error", "settings"]),


    "CFLibraryStore.mm": dict(skip=["extractHeaderMetaForPath_width_height_capturedAt_camera",
        "importExternalEntries_collections_sourceName", "saveGradedThumbnailFromJPEG_forPhotoId", "dealloc",
        "thumbnailDataForPhotoId_preferOriginal"], drop=["cf_sha256_id"], patches=[
        ("- (instancetype)initWithBaseDirectory:(NSString*)baseDir cacheDirectory:(NSString*)cacheDir {\n    self = [super init];\n    if (!self) return nil;\n",
         "- (BOOL)start:(NSString*)baseDir catalog:(NSString*)cacheDir {\n"),
        (".fileSize==0) return nil;\n    if (sqlite3_open(", ".fileSize==0) return NO;\n    if (sqlite3_open("),
        ("_db = nullptr; }\n        return nil;", "_db = nullptr; }\n        return NO;"),
        ("sqlite3_column_int(check,0)==1;\n        sqlite3_finalize(check);\n        if (!ok) return nil;", "sqlite3_column_int(check,0)==1;\n        sqlite3_finalize(check);\n        if (!ok) return NO;"),
        ("NSDirectoryEnumerator<NSURL*>* en", "NSArray* en"),
        ("fmt.locale=[", "fmt->locale=["), ("fmt.dateFormat=automatic", "fmt->dateFormat=automatic"), ("fmt.dateFormat = @", "fmt->dateFormat = @"),
        ("if (err) sqlite3_free(err);\n        return nil;", "if (err) sqlite3_free(err);\n        return NO;"),
        ("        sqlite3_finalize(st);\n    }\n    return self;", "        sqlite3_finalize(st);\n    }\n    return YES;"),
    ]),
    "CFFilmFrame.mm": dict(only=["parse_ymd_digits", "fnv1a_32", "cf_format_quartz_date", "cf_parse_film_frame_options"]),
    "ChromaFilmApp.mm": dict(skip=["initWithFrame_configuration", "draggingEntered", "draggingExited", "performDragOperation", "init", "startSession",
        "applicationDidFinishLaunching", "application_openURLs", "windowShouldClose", "applicationShouldTerminateAfterLastWindowClosed", "dealloc",
        "applicationShouldTerminate", "applicationWillTerminate", "webView_startURLSchemeTask", "webView_stopURLSchemeTask"], drop=["main"]),
    "KomaRenderPipeline.inc": dict(skip=["runClosedLoopReferenceMatch_srcStats_entry_thumbDataUrl_forAgent",
        "renderPhotoImageForId_fullRes_bits16_outFormatMm_outRecipeId_outFilmCode", "resolvePaths", "initializeEngine_capacity", "applyMetalCanvasPresentation"], patches=[
        # The canvas has its own D3D11 device, so every frame goes through the float path.
        cut("KomaRenderPipeline.inc", "    id<MTLDevice> dev = (__bridge", "    const CFSoftProofMode proof"),
        ("    id<MTLTexture> tex = nil;\n", ""),
        cut("KomaRenderPipeline.inc", "    if (identityPlane) {\n        const uint32_t slot", "        std::vector<float> rawDisplay", "    {\n"),
        ("        float* mapped = KomaPhoto::project_extended(rawDisplay.data(), plane);", """        float* mapped;
        if (identityPlane) {
            mapped = static_cast<float*>(malloc(rawDisplay.size() * sizeof(float)));
            if (mapped) memcpy(mapped, rawDisplay.data(), rawDisplay.size() * sizeof(float));
        } else mapped = KomaPhoto::project_extended(rawDisplay.data(), plane);"""),
        cut("KomaRenderPipeline.inc", "        self.metalCanvas.inputColorSpace", "        if (compareBuf) {",
            "        if (projDisplay) [self.metalCanvas uploadRGBAFloat32Buffer:projDisplay.get() width:dispW height:dispH isCompare:NO];\n"),
    ]),
    "KomaCatalogSession.inc": dict(skip=["buildMainMenu", "menuAgentConfig", "presentExternalCatalogDialog"], drop=["agentConfig"], patches=[
        cut("KomaCatalogSession.inc", "    if (self.editorMenu) {", "    if (notifyWeb) {"),
        cut("KomaCatalogSession.inc", "                ChromaFilmAppDelegate* next=", "            });\n        });\n    }];\n}\n\n- (void)menuCatalogs",
            "                [self reopenCatalog:key];\n"),
        ("    NSDictionary* legacy=[defaults persistentDomainForName:[@\"dev.koma.\" stringByAppendingString:entry[1]]];\n", "    NSDictionary* legacy=nil;\n"),
    ]),
    "KomaWebBridge.inc": dict(patches=[
        ("message.body", "message->body()"),
        ("self.softProofMode = nextMode;", "[self setSoftProofMode:nextMode];"),
        cut("KomaWebBridge.inc", "        uint64_t ticket=++_selectionTicket;\n        NSString* root", "        return;\n    }\n\n    if ([action isEqual:@\"gradeSample\"])",
            """        [self callJS:@"onSelection" withDict:@{@"token":body[@"token"] ?: @0,@"photoId":pid,@"kind":@(kind),@"raster":@"",@"reason":@"%s"}];
""" % LATER),
        cut("KomaWebBridge.inc", "    if ([action isEqualToString:@\"pickReferencePhoto\"])", "}\n\n\n@end",
            "    [self callJS:@\"onToast\" withDict:@{@\"message\":@\"%s\"}];\n" % LATER),
        cut("KomaWebBridge.inc", "                        NSMutableCharacterSet* bad", "                        if (!safe.length)", "                        NSString* safe = safe_file_name(vname);\n"),
        ("[NSPropertyListSerialization propertyList:presets\n                isValidForFormat:NSPropertyListBinaryFormat_v1_0]", "[NSJSONSerialization isValidJSONObject:presets]"),
        ("@([[NSBundle.mainBundle objectForInfoDictionaryKey:@\"KomaLibraryName\"] hasPrefix:@\"Koma Color\"])", "@NO"),
    ]),
    "KomaExportService.inc": dict(patches=[
        cut("KomaExportService.inc", "    NSScrollView* scroll=", "    [alert addButtonWithTitle:@\"重试失败项\"]",
            "    alert.details=[messages componentsJoinedByString:@\"\\n\\n\"];\n"),
    ]),
}

os.makedirs(OUT, exist_ok=True)
used = {}
for name, opt in FILES.items():
    text, decls, sels = translate(os.path.join(SRC, name), **opt)
    out = os.path.join(OUT, os.path.splitext(name)[0] + (".cpp.inc" if name.endswith((".mm", ".inc")) else ".hpp"))
    if name == "ChromaFilmApp.mm":      # types the controller class needs, then the class's methods
        at = text.index("static ChromaFilmAppDelegate* activeController;")
        with open(os.path.join(OUT, "ChromaFilmTypes.hpp"), "w", encoding="utf-8", newline="\n") as f: f.write(text[:at])
        text = text[at:].split("\n", 1)[1]
    with open(out, "w", encoding="utf-8", newline="\n") as f: f.write("// Generated from app/src/%s. Do not edit.\n" % name + text)
    for s, line in sels.items(): used.setdefault(s, f"{name}:{line}")
    for cls, d in decls.items():
        with open(os.path.join(OUT, cls + "." + os.path.splitext(name)[0] + ".decl"), "w", encoding="utf-8", newline="\n") as f: f.write("\n".join(d) + "\n")
if "-v" in sys.argv:
    for s in sorted(used): print(s, used[s])
