// Lets the unmodified original engine (engine/src/*.mm) run on a Mac without a usable GPU.
// It implements only the Metal calls that engine makes and hands each dispatch to the CPU
// reference kernels, which checks the host code of the port: pass order, parameters,
// texture formats and recipe loading. It does not check the Metal compiler or GPU rounding.
//
// Build with -DMTLCreateSystemDefaultDevice=KomaFakeDevice
//            -DMTLFunctionConstantValues=KomaConstants
//            -DMTLComputePipelineDescriptor=KomaPipelineDescriptor
// so that the engine and the Metal headers refer to the classes below.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include "gpu.hpp"

#include <map>
#include <stdexcept>

#pragma clang diagnostic ignored "-Wincomplete-implementation"
#pragma clang diagnostic ignored "-Wobjc-protocol-property-synthesis"

static Gpu& gpu() {
    static std::unique_ptr<Gpu> g = make_cpu_gpu();
    return *g;
}

[[noreturn]] static void unsupported(const char* what) {
    std::fprintf(stderr, "fake Metal: unsupported %s\n", what);
    std::exit(4);
}

@interface KFTexture : NSObject
@property NSUInteger width, height, depth;
@property MTLTextureUsage usage;
@end
@implementation KFTexture {
@public
    Tex tex;
}
- (void)replaceRegion:(MTLRegion)r mipmapLevel:(NSUInteger)l withBytes:(const void*)p bytesPerRow:(NSUInteger)row {
    if (r.origin.x || r.origin.y || r.size.width != _width || r.size.height != _height || row % 16) unsupported("partial upload");
    gpu().upload(tex, (const float*)p, row / 16);
}
- (void)replaceRegion:(MTLRegion)r mipmapLevel:(NSUInteger)l slice:(NSUInteger)s withBytes:(const void*)p
          bytesPerRow:(NSUInteger)row bytesPerImage:(NSUInteger)image {
    if (r.size.width != _width || r.size.depth != _width || row != _width * 16 || image != row * _width) unsupported("volume upload");
    tex = gpu().volume(uint32_t(_width), (const float*)p);
}
- (void)getBytes:(void*)p bytesPerRow:(NSUInteger)row fromRegion:(MTLRegion)r mipmapLevel:(NSUInteger)l {
    if (r.origin.x || r.origin.y || r.size.width != _width || r.size.height != _height || row != _width * 16) unsupported("partial readback");
    gpu().readback(tex, (float*)p);
}
@end

@interface KFBuffer : NSObject
@end
@implementation KFBuffer {
@public
    std::vector<uint8_t> data;
}
- (void*)contents { return data.data(); }
- (NSUInteger)length { return data.size(); }
@end

// Function constants 0..3, in the order the shader file declares them.
@implementation KomaConstants {
@public
    bool set[4];
}
- (void)setConstantValue:(const void*)v type:(MTLDataType)t atIndex:(NSUInteger)i {
    if (t != MTLDataTypeBool || i > 3) unsupported("function constant");
    set[i] = *(const bool*)v;
}
@end

@interface KFFunction : NSObject
@property(copy) NSString* name;
@end
@implementation KFFunction
@end

@implementation KomaPipelineDescriptor
@synthesize computeFunction = _computeFunction;
@synthesize binaryArchives = _binaryArchives;
@end

@interface KFPipeline : NSObject
@property(copy) NSString* name;
@end
@implementation KFPipeline
- (NSUInteger)threadExecutionWidth { return 32; }
- (NSUInteger)maxTotalThreadsPerThreadgroup { return 1024; }
@end

@interface KFLibrary : NSObject
@end
@implementation KFLibrary
- (id)newFunctionWithName:(NSString*)n {
    KFFunction* f = [KFFunction new];
    f.name = n;
    return f;
}
- (id)newFunctionWithName:(NSString*)n constantValues:(KomaConstants*)c error:(NSError**)e {
    NSMutableString* s = [n mutableCopy];
    if (c->set[0]) [s appendString:@".endura"];
    if (c->set[1]) [s appendString:@".night"];
    if (c->set[2]) [s appendString:@".density"];
    if (c->set[3]) [s appendString:@".wide"];
    return [self newFunctionWithName:s];
}
@end

// Work runs as soon as it is encoded. The engine never changes a buffer between encoding
// and commit, so the order of effects is the same.
@interface KFEncoder : NSObject
@end
@implementation KFEncoder {
    NSString* kernel;
    std::map<NSUInteger, Tex> tex;
    std::map<NSUInteger, std::vector<uint8_t>> buf;
    KFBuffer* bins;  // buffer 0, the only one a kernel writes
}
- (void)setComputePipelineState:(KFPipeline*)p { kernel = p.name; }
- (void)setTexture:(KFTexture*)t atIndex:(NSUInteger)i { tex[i] = t->tex; }
- (void)setBuffer:(KFBuffer*)b offset:(NSUInteger)o atIndex:(NSUInteger)i {
    if (o) unsupported("buffer offset");
    buf[i] = b->data;
    if (i == 0) bins = b;
}
- (void)setBytes:(const void*)p length:(NSUInteger)n atIndex:(NSUInteger)i {
    buf[i].assign((const uint8_t*)p, (const uint8_t*)p + n);
}
- (void)dispatchThreads:(MTLSize)s threadsPerThreadgroup:(MTLSize)g {
    std::vector<Tex> t;
    std::vector<Arg> a;
    for (auto& [i, v] : tex) {
        if (i != t.size()) unsupported("gap in texture slots");
        t.push_back(v);
    }
    for (auto& [i, v] : buf) {
        if (i != a.size()) unsupported("gap in buffer slots");
        a.emplace_back((const void*)v.data(), v.size());
    }
    try {
        gpu().dispatch(kernel.UTF8String, t, a, uint32_t(s.width), uint32_t(s.height));
    } catch (const std::exception& e) {
        unsupported(kernel.UTF8String);
    }
}
- (void)dispatchThreadgroups:(MTLSize)s threadsPerThreadgroup:(MTLSize)g {
    if (![kernel isEqualToString:@"k_histogram_256"] || g.width != 16 || g.height != 16) unsupported("dispatchThreadgroups");
    const Tex& src = tex.at(0);
    uint32_t size[2];
    memcpy(size, buf.at(1).data(), sizeof size);
    if (size[0] != src->width || size[1] != src->height || s.width != (src->width + 15) / 16 || s.height != (src->height + 15) / 16 ||
        bins->data.size() != Gpu::kHistogramWords * 4) unsupported("histogram arguments");
    for (uint8_t v : bins->data) if (v) unsupported("histogram bins that were not cleared");
    gpu().histogram(src, (uint32_t*)bins->data.data());
}
- (void)endEncoding {}
// Blit encoder
- (void)copyFromTexture:(KFTexture*)a toTexture:(KFTexture*)b { gpu().copy(a->tex, b->tex); }
- (void)copyFromTexture:(KFTexture*)a sourceSlice:(NSUInteger)as sourceLevel:(NSUInteger)al sourceOrigin:(MTLOrigin)ao
             sourceSize:(MTLSize)sz toTexture:(KFTexture*)b destinationSlice:(NSUInteger)bs destinationLevel:(NSUInteger)bl
      destinationOrigin:(MTLOrigin)bo {
    if (ao.x || ao.y || bo.x || bo.y || sz.width != a.width || sz.height != a.height || b.width != a.width || b.height != a.height)
        unsupported("partial copy");
    gpu().copy(a->tex, b->tex);
}
@end

@interface KFCommandBuffer : NSObject
@end
@implementation KFCommandBuffer
- (id)computeCommandEncoder { return [KFEncoder new]; }
- (id)blitCommandEncoder { return [KFEncoder new]; }
- (void)commit {}
- (void)waitUntilCompleted {}
- (MTLCommandBufferStatus)status { return MTLCommandBufferStatusCompleted; }
- (NSError*)error { return nil; }
@end

@interface KFQueue : NSObject
@end
@implementation KFQueue
- (id)commandBuffer { return [KFCommandBuffer new]; }
@end

@interface KFDevice : NSObject
@end
@implementation KFDevice
- (NSString*)name { return @"original host code on the CPU reference"; }
- (id)newCommandQueue { return [KFQueue new]; }
- (id)newLibraryWithSource:(NSString*)s options:(MTLCompileOptions*)o error:(NSError**)e { return [KFLibrary new]; }
- (id)newComputePipelineStateWithDescriptor:(KomaPipelineDescriptor*)d options:(MTLPipelineOption)o reflection:(void*)r error:(NSError**)e {
    KFPipeline* p = [KFPipeline new];
    p.name = ((KFFunction*)(id)d.computeFunction).name;
    return p;
}
- (id)newBufferWithBytes:(const void*)p length:(NSUInteger)n options:(MTLResourceOptions)o {
    KFBuffer* b = [KFBuffer new];
    b->data.assign((const uint8_t*)p, (const uint8_t*)p + n);
    return b;
}
- (id)newBufferWithLength:(NSUInteger)n options:(MTLResourceOptions)o {
    KFBuffer* b = [KFBuffer new];
    b->data.resize(n);
    return b;
}
- (id)newTextureWithDescriptor:(MTLTextureDescriptor*)d {
    KFTexture* t = [KFTexture new];
    t.width = d.width;
    t.height = d.height;
    t.depth = d.depth;
    t.usage = d.usage;
    if (d.textureType == MTLTextureType3D) return t;  // filled by replaceRegion
    if (d.pixelFormat != MTLPixelFormatRGBA32Float && d.pixelFormat != MTLPixelFormatRGBA16Float) unsupported("pixel format");
    t->tex = gpu().texture(uint32_t(d.width), uint32_t(d.height),
                           d.pixelFormat == MTLPixelFormatRGBA16Float ? Format::RGBA16F : Format::RGBA32F);
    return t;
}
@end

extern "C" id<MTLDevice> KomaFakeDevice(void) { return (id<MTLDevice>)(id)[KFDevice new]; }
