// ============================================================================
//  DomeWarpMetal.mm -- Metal dispatch for DomeWarp.
//
//  The shader is compiled from embedded source at first use and cached per
//  device. That avoids shipping a .metallib and having to locate it inside the
//  bundle at runtime, at the cost of a one-off compile of a few hundred ms.


// Copyright (C) 2026 Kael Alden LLC
//
// This file is part of DomeWarp. DomeWarp is free software: you can
// redistribute it and/or modify it under the terms of the GNU General Public
// License as published by the Free Software Foundation, either version 3 of
// the License, or (at your option) any later version. See the LICENSE file
// in the repository root, or <https://www.gnu.org/licenses/>.
// ============================================================================

#import <Metal/Metal.h>
#import <Foundation/Foundation.h>

#include "DomeWarpMetal.h"
#include "DomeWarpLog.h"
#include "DomeWarpKernelSource.h"   // generated: kDomeWarpMSLSource

#include <mutex>
#include <map>

static std::mutex gPipelineMutex;

static id<MTLComputePipelineState> DomeWarpPipeline(id<MTLDevice> device, const char **msg)
{
    static NSMutableDictionary *cache = nil;
    static NSMutableSet *failed = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        cache  = [[NSMutableDictionary alloc] init];
        failed = [[NSMutableSet alloc] init];
    });

    std::lock_guard<std::mutex> lock(gPipelineMutex);

    NSNumber *key = @(device.registryID);
    id<MTLComputePipelineState> pso = cache[key];
    if (pso) return pso;

    // Cache failures too, or a broken shader recompiles on every single frame.
    if ([failed containsObject:key])
    {
        if (msg) *msg = "Metal shader previously failed to compile";
        return nil;
    }

    dwLog("[DomeWarp] compiling Metal shader for device: %s\n", [device.name UTF8String]);

    NSError *error = nil;
    MTLCompileOptions *opts = [[MTLCompileOptions alloc] init];
    opts.fastMathEnabled = YES;

    NSString *source = [NSString stringWithUTF8String:kDomeWarpMSLSource];
    id<MTLLibrary> lib = [device newLibraryWithSource:source options:opts error:&error];
    if (!lib)
    {
        dwLog("[DomeWarp] METAL SHADER COMPILE FAILED\n%s\n",
              [[error localizedDescription] UTF8String]);

        // Write the exact source we handed the compiler, so it can be built by
        // hand:  xcrun -sdk macosx metal -c /tmp/DomeWarp_shader.metal
        FILE *f = fopen("/tmp/DomeWarp_shader.metal", "w");
        if (f) { fputs(kDomeWarpMSLSource, f); fclose(f); }
        dwLog("[DomeWarp] shader source written to /tmp/DomeWarp_shader.metal\n");

        [failed addObject:key];
        if (msg) *msg = "Metal shader failed to compile";
        return nil;
    }

    id<MTLFunction> fn = [lib newFunctionWithName:@"domeWarpKernel"];
    if (!fn)
    {
        dwLog("[DomeWarp] domeWarpKernel not found in compiled library\n");
        [failed addObject:key];
        if (msg) *msg = "domeWarpKernel not found in compiled library";
        return nil;
    }

    pso = [device newComputePipelineStateWithFunction:fn error:&error];
    if (!pso)
    {
        dwLog("[DomeWarp] pipeline creation failed: %s\n",
              [[error localizedDescription] UTF8String]);
        [failed addObject:key];
        if (msg) *msg = "Metal pipeline state creation failed";
        return nil;
    }

    cache[key] = pso;
    dwLog("[DomeWarp] Metal shader compiled OK\n");
    return pso;
}

int DomeWarpRunMetal(void *pMetalCmdQueue,
                     const void *srcMTLBuffer,
                     void *dstMTLBuffer,
                     const DwParams *params,
                     const DwGPUDims *dims,
                     int waitForCompletion,
                     const char **msg)
{
    @autoreleasepool
    {
        if (!pMetalCmdQueue || !srcMTLBuffer || !dstMTLBuffer)
        {
            if (msg) *msg = "null Metal handle";
            return 1;
        }

        id<MTLCommandQueue> queue = (__bridge id<MTLCommandQueue>)pMetalCmdQueue;
        id<MTLDevice> device = queue.device;

        id<MTLComputePipelineState> pso = DomeWarpPipeline(device, msg);
        if (!pso) return 2;

        id<MTLBuffer> srcBuf = (__bridge id<MTLBuffer>)(void *)srcMTLBuffer;
        id<MTLBuffer> dstBuf = (__bridge id<MTLBuffer>)dstMTLBuffer;

        id<MTLCommandBuffer> cmd = [queue commandBuffer];
        id<MTLComputeCommandEncoder> enc = [cmd computeCommandEncoder];

        [enc setComputePipelineState:pso];
        [enc setBuffer:srcBuf offset:0 atIndex:0];
        [enc setBuffer:dstBuf offset:0 atIndex:1];
        [enc setBytes:params length:sizeof(DwParams)  atIndex:2];
        [enc setBytes:dims   length:sizeof(DwGPUDims) atIndex:3];

        // Apple GPUs support non-uniform threadgroups, so no padding needed.
        const NSUInteger tgW = 16, tgH = 16;
        MTLSize threadgroup = MTLSizeMake(tgW, tgH, 1);
        MTLSize grid = MTLSizeMake((NSUInteger)dims->winW, (NSUInteger)dims->winH, 1);
        [enc dispatchThreads:grid threadsPerThreadgroup:threadgroup];

        [enc endEncoding];

        // The host owns the queue; enqueue and let Resolve sequence it.
        [cmd commit];

        // Only when diagnostics are on -- otherwise we stall Resolve's pipeline.
        if (waitForCompletion) { [cmd waitUntilCompleted]; }
    }
    return 0;
}

void *DomeWarpMetalBufferContents(void *mtlBuffer)
{
    if (!mtlBuffer) return 0;
    id<MTLBuffer> buf = (__bridge id<MTLBuffer>)mtlBuffer;
    if (buf.storageMode == MTLStorageModePrivate) return 0;   // not host-visible
    return [buf contents];
}

void DomeWarpMetalDidModify(void *mtlBuffer)
{
#if TARGET_OS_OSX
    if (!mtlBuffer) return;
    id<MTLBuffer> buf = (__bridge id<MTLBuffer>)mtlBuffer;
    if (buf.storageMode == MTLStorageModeManaged)
        [buf didModifyRange:NSMakeRange(0, buf.length)];
#endif
}
