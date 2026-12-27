"""Generate the C++ form of the original app sources. Usage: generate.py app/src outdir"""
import os, sys
sys.path.insert(0, os.path.dirname(__file__))
from objc2cpp import translate

SRC, OUT = sys.argv[1], sys.argv[2]

def cut(name, start, end, new=""):
    """A patch that replaces everything from `start` up to, not including, `end`."""
    s = open(os.path.join(SRC, name), encoding="utf-8").read().replace("\r\n", "\n")
    a = s.index(start); return s[a:s.index(end, a + 1)], new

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
        "build_export_metadata", "encode_hdr_gain_map_data", "save_cgimage_to_url", "raw_preview"], patches=[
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


    # Catalogs written on Windows keep their drive letters, and a moved photo is looked for on every drive.
    "KomaExternalCatalog.hpp": dict(patches=[
        cut("KomaExternalCatalog.hpp", "    // Strip Windows drive letter prefix", "    return s;\n}\n\n// Smart read-only", ""),
        ("NSArray<NSString*>* vols = [fm contentsOfDirectoryAtPath:@\"/Volumes\" error:nil];", "NSArray<NSString*>* vols = drive_roots();"),
        cut("KomaExternalCatalog.hpp", "        NSString* volTail = nil;", "        for (NSString* vol in vols) {", "        NSString* volTail = volume_tail(normRoot);\n"),
        ("NSString* vbase = [@\"/Volumes\" stringByAppendingPathComponent:vol];", "NSString* vbase = vol;"),
        ("std::string rootCol = pathCols.count(\"ZMACROOT\") ? \"ZMACROOT\"", "std::string rootCol = pathCols.count(\"ZWINROOT\") ? (pathCols.count(\"ZMACROOT\") ? \"ZWINROOT, p.ZMACROOT\" : \"ZWINROOT\") : pathCols.count(\"ZMACROOT\") ? \"ZMACROOT\""),
        ("[macRoot hasPrefix:@\"/\"] ? macRoot", "[macRoot hasPrefix:@\"/\"] || volume_tail(macRoot) ? macRoot"),
        ("        if (!full.length) continue;\n", "        if (!full.length) continue;\n        if ([full hasPrefix:@\"/\"] && volume_tail([full substringFromIndex:1])) full = [full substringFromIndex:1];\n"),
        ("    @try {\n", "    {\n        struct Clean { id path; ~Clean() { [[NSFileManager defaultManager] removeItemAtPath:path error:nil]; } } cleanup{stageDir};\n"),
        ("    } @finally {\n        [fm removeItemAtPath:stageDir error:nil];\n    }", "    }"),
    ]),
    "CFLibraryStore.mm": dict(skip=["extractHeaderMetaForPath_width_height_capturedAt_camera",
        "saveGradedThumbnailFromJPEG_forPhotoId", "dealloc",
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
    "CFMount.mm": dict(drop=["clean", "cf_photo_metadata", "backdrop"], patches=[
        ("[m[@\"align\"] ?: @\"auto\" isEqual:@\"auto\"]", "[[NSString stringWithFormat:@\"%@\", m[@\"align\"] ?: @\"auto\"] isEqual:@\"auto\"]"),
        ("NSGraphicsContext.currentContext.CGContext", "[NSGraphicsContext currentContext]->CGContext"),
        ("[ink colorWithAlphaComponent:.5].CGColor", "[ink colorWithAlphaComponent:.5]"),
    ]),
    "CFFilmFrame.mm": dict(drop=["cf_extract_photo_date_ymd"], patches=[
        cut("CFFilmFrame.mm", "    NSShadow* glow = [[NSShadow alloc] init];", "    NSDictionary* attrs = @{",
            """    NSDictionary* glow = @{@"color": [NSColor colorWithSRGBRed:r green:g blue:b alpha:0.42], @"blur": @(std::max<CGFloat>(fontSize * 0.18, 1.2))};

"""),
        ("(__bridge CGImageRef)items.firstObject[@\"image\"]", "image_of(items.firstObject[@\"image\"])"), ("(__bridge CGImageRef)it[@\"image\"]", "image_of(it[@\"image\"])"),
    ]),
    "ChromaFilmApp.mm": dict(skip=["initWithFrame_configuration", "draggingEntered", "draggingExited", "performDragOperation", "init", "startSession",
        "applicationDidFinishLaunching", "application_openURLs", "windowShouldClose", "applicationShouldTerminateAfterLastWindowClosed", "dealloc",
        "applicationShouldTerminate", "applicationWillTerminate", "webView_startURLSchemeTask", "webView_stopURLSchemeTask"], drop=["main"]),
    "KomaReferenceMatch.hpp": dict(patches=[
        cut("KomaReferenceMatch.hpp", "            CGImageRef p3Img = CGBitmapContextCreateImage(ctx);", "        }\n        CGContextRelease(ctx);",
            "            if (CGImageRef p3Img = CGBitmapContextCreateImage(ctx)) { *outThumbJpeg = encode_cgimage_to_jpeg(p3Img, 0.84f); CGImageRelease(p3Img); }\n"),
    ]),
    "KomaAutoGrade.hpp": {},
    # The subject model, the sky model and the feature print run in app/ai_models.hpp; everything around them is the original.
    "KomaSelection.hpp": dict(drop=["foreground"], patches=[
        ("const Plane& in,Plane& out,", "const Plane& from,Plane& out,"), ("sum+=in[", "sum+=from["), ("sum-=in[", "sum-=from["),
        cut("KomaSelection.hpp", "    static MLModel* model=nil;", "    constexpr int N=320;"),
        cut("KomaSelection.hpp", "    auto array=[[MLMultiArray", "    float hi=*std::max_element",
            """    if (data.empty())return {};
    std::vector<float> input(3*N*N);
    float avg[]={.485f,.456f,.406f},sd[]={.229f,.224f,.225f};
    for(int c=0;c<3;c++)for(int i=0;i<N*N;i++)input[c*N*N+i]=(data[i*4+c]/255.f-avg[c])/sd[c];
    Plane map=sky_scores(input,root,reason);
    if (map.empty())return {};
"""),
    ]),
    "KomaBurstCluster.hpp": dict(drop=["compute_feature_print"], patches=[
        ("VNFeaturePrintObservation* fp = nil;", "std::vector<float> fp;"),
        ("if (items[i].fp && items[j].fp) {", "if (!items[i].fp.empty() && !items[j].fp.empty()) {"),
        cut("KomaBurstCluster.hpp", "                NSError* err = nil;\n                if ([items[i].fp computeDistance", "            } else {\n                d = stats_fallback_distance(items[i].stats, items[j].stats);\n            }\n            distMat",
            "                d = feature_distance(items[i].fp, items[j].fp);\n                usedVision = true;\n"),
        ("NSString* path = @\"\";", "NSString* filePath = @\"\";"), ("item.path", "item.filePath"),
        ("apple_vision_feature_print", "dinov2_small_feature_print"),
    ]),
    "KomaVisualProof.hpp": dict(drop=["draw_label_pill"], patches=[
        ("draw_label_pill(ctx, leftLabel ?: @\"ORIGINAL\"", "draw_pill(ctx, leftLabel ? leftLabel : @\"ORIGINAL\""), ("draw_label_pill(ctx, rightLabel ?: @\"GRADED\"", "draw_pill(ctx, rightLabel ? rightLabel : @\"GRADED\""),
        ("return out ?: CGImageRetain(src);", "return out ? out : CGImageRetain(src);"), ("return out ?: CGImageRetain(rightImg);", "return out ? out : CGImageRetain(rightImg);"),
        cut("KomaVisualProof.hpp", "    NSGraphicsContext* prev = [NSGraphicsContext currentContext];\n    NSGraphicsContext* nsCtx = [NSGraphicsContext graphicsContextWithCGContext:ctx flipped:NO];\n    [NSGraphicsContext setCurrentContext:nsCtx];\n    NSDictionary* hdrAttr", "    NSString* summary",
            """    draw_text(ctx, @"RGB HISTOGRAM", p1.origin.x, hudH - 22, 11, true, .78);
    draw_text(ctx, @"TONE & RGB CURVES", p2.origin.x, hudH - 22, 11, true, .78);
    draw_text(ctx, @"GAMUT & SCOPES", p3.origin.x, hudH - 22, 11, true, .78);
"""),
        cut("KomaVisualProof.hpp", "    [summary drawInRect:", "    CGImageRef out = CGBitmapContextCreateImage(ctx);\n    CGContextRelease(ctx);\n    return out;\n}\n\n} // namespace",
            "    draw_text_box(ctx, summary, CGRectMake(p3.origin.x + 10, p3.origin.y + 8, p3.size.width - 20, p3.size.height - 16), 11, .92);\n"),
    ]),
    # Tool names, parameters and error codes stay as they are; only descriptions that would be untrue here change.
    "KomaAgentProtocol.hpp": dict(patches=[
        ("(on-device Apple Vision feature prints)", "(on-device feature prints)"), ("(Vision subject kind=5, Core ML sky kind=6)", "(subject kind=5, sky kind=6)"),
        ("optional ISO/Apple HDR Gain Map", "optional ISO HDR Gain Map"),
    ]),
    "KomaAgent.hpp": dict(drop=["filename", "photo"], patches=[
        ("On-device Apple Vision burst similarity", "On-device burst similarity"), ("GPU Metal", "GPU"),
        ("[[color substringFromIndex:1] rangeOfCharacterFromSet:[NSCharacterSet characterSetWithCharactersInString:@\"0123456789abcdefABCDEF\"].invertedSet].location!=NSNotFound", "color.UTF8String[1+strspn(color.UTF8String+1,\"0123456789abcdefABCDEF\")]"),
    ]),
    "KomaAgentMasks.hpp": {},
    "KomaAgentSession.inc": dict(patches=[
        ("__block NSDictionary* lastBase=nil;", "static NSDictionary* lastBase;"),   # one session per process
        ("NSBundle.mainBundle.infoDictionary", "[NSBundle.mainBundle infoDictionary]"), ("owner.editorSession", "owner->editorSession"), ("return serve(mcp", "return KomaAgent::serve(mcp"), ("item.path", "item.filePath"), ("c.path=", "c.filePath="),
        ("CGImageRef image=nil;", "CGImageRef image=nullptr;"),
        ("![*jpeg length]", "!(*jpeg).length"),
        cut("KomaAgentSession.inc", "                        NSMutableCharacterSet* bad=", "                        if (safe.length) vtag", "                        NSString* safe=safe_file_name(vname);\n"),
        ("AgentControl.plist", "agent-control.json"),
        cut("KomaAgentSession.inc", "    NSDictionary* prefs=[NSDictionary dictionaryWithContentsOfFile", "}\n\n- (BOOL)rememberEditorControl",
            "    NSData* saved=[NSData dataWithContentsOfFile:[self editorApprovalPath]];\n    NSDictionary* prefs=saved ? [NSJSONSerialization JSONObjectWithData:saved options:0 error:nil] : nil;\n    return is_boolean(prefs[@\"allowEditor\"]) && [prefs[@\"allowEditor\"] boolValue];\n"),
        ("![@{@\"allowEditor\":@(enabled)} writeToFile:[self editorApprovalPath] atomically:YES]", "![[NSJSONSerialization dataWithJSONObject:@{@\"allowEditor\":@(enabled)} options:0 error:nil] writeToFile:[self editorApprovalPath] atomically:YES]"),
        ("Local programs under your macOS account", "Local programs under your Windows account"),
    ]),
    "KomaRenderPipeline.inc": dict(skip=["resolvePaths", "initializeEngine_capacity", "applyMetalCanvasPresentation"], patches=[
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
    "KomaCatalogSession.inc": dict(skip=["buildMainMenu", "menuAgentConfig"], patches=[
        ("NSBundle.mainBundle.executablePath", "[NSBundle.mainBundle executablePath]"),
        cut("KomaCatalogSession.inc", "    if (self.editorMenu) {", "    if (notifyWeb) {"),
        cut("KomaCatalogSession.inc", "                ChromaFilmAppDelegate* next=", "            });\n        });\n    }];\n}\n\n- (void)menuCatalogs",
            "                [self reopenCatalog:key];\n"),
        ("    NSDictionary* legacy=[defaults persistentDomainForName:[@\"dev.koma.\" stringByAppendingString:entry[1]]];\n", "    NSDictionary* legacy=nil;\n"),
    ]),
    "KomaWebBridge.inc": dict(patches=[
        ("message.body", "message->body()"),
        ("self.softProofMode = nextMode;", "[self setSoftProofMode:nextMode];"),
        ("@\"image\": (__bridge id)img,", "@\"image\": image_id(img),"), ("panel.nameFieldStringValue", "panel->nameFieldStringValue"),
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
    with open(out, "w", encoding="utf-8", newline="\n") as f: f.write("// Generated from app/src/%s. Do not edit.\n%s" % (name, "#pragma once\n" if out.endswith(".hpp") else "") + text)
    for s, line in sels.items(): used.setdefault(s, f"{name}:{line}")
    for cls, d in decls.items():
        with open(os.path.join(OUT, cls + "." + os.path.splitext(name)[0] + ".decl"), "w", encoding="utf-8", newline="\n") as f: f.write("\n".join(d) + "\n")
if "-v" in sys.argv:
    for s in sorted(used): print(s, used[s])
