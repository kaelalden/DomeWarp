// ============================================================================
//  DomeWarpKernel.cu
//
//  CUDA render path. Unlike the Metal kernel, which is compiled from embedded
//  source at runtime, this is compiled by nvcc at build time and can simply
//  #include the core. It calls the same dwMapPixel as the CPU path and the
//  unit tests.
//
//  Buffer layout matches the Metal kernel exactly: float4 RGBA, bottom-up rows,
//  stride in float4 units, origin at the bounds corner.
// ============================================================================

#include <cuda_runtime.h>
#include "DomeWarpCore.h"
#include "DomeWarpCuda.h"

// CUDA's float4 has no arithmetic operators by default, so keep it explicit.
__device__ inline float4 dwZero4()
{
    return make_float4(0.0f, 0.0f, 0.0f, 0.0f);
}

__device__ inline float4 dwScale4(float4 a, float s)
{
    return make_float4(a.x * s, a.y * s, a.z * s, a.w * s);
}

__device__ inline float4 dwAdd4(float4 a, float4 b)
{
    return make_float4(a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w);
}

__device__ inline float4 dwLerp4(float4 a, float4 b, float t)
{
    return make_float4(a.x + (b.x - a.x) * t,
                       a.y + (b.y - a.y) * t,
                       a.z + (b.z - a.z) * t,
                       a.w + (b.w - a.w) * t);
}

// ------------------------------------------------------------------ sampling --
__device__ inline float4 dwFetchTexel(const float4 *src,
                                      int x, int y,
                                      int W, int H, int ox, int oy, int stride,
                                      int wrapX, int srcPre)
{
    // x, y, W, H are relative to the input eye rectangle (the whole frame
    // unless a stereo layout is in use); ox, oy place it in the buffer.
    if (wrapX)
    {
        int rx = x % W;
        if (rx < 0) rx += W;
        x = rx;
    }
    else
    {
        x = x < 0 ? 0 : (x > W - 1 ? W - 1 : x);
    }
    y = y < 0 ? 0 : (y > H - 1 ? H - 1 : y);

    float4 c = src[(size_t)(y + oy) * (size_t)stride + (size_t)(x + ox)];

    // Filtering across an alpha edge is only correct on premultiplied values.
    if (srcPre == 0)
    {
        c.x *= c.w;
        c.y *= c.w;
        c.z *= c.w;
    }
    return c;
}

__device__ inline float4 dwSampleBilinear(const float4 *src,
                                          float sx, float sy,
                                          int W, int H, int ox, int oy, int stride,
                                          int wrapX, int srcPre)
{
    float fx0 = floorf(sx);
    float fy0 = floorf(sy);
    int   x0  = (int)fx0;
    int   y0  = (int)fy0;
    float tx  = sx - fx0;
    float ty  = sy - fy0;

    float4 c00 = dwFetchTexel(src, x0,     y0,     W, H, ox, oy, stride, wrapX, srcPre);
    float4 c10 = dwFetchTexel(src, x0 + 1, y0,     W, H, ox, oy, stride, wrapX, srcPre);
    float4 c01 = dwFetchTexel(src, x0,     y0 + 1, W, H, ox, oy, stride, wrapX, srcPre);
    float4 c11 = dwFetchTexel(src, x0 + 1, y0 + 1, W, H, ox, oy, stride, wrapX, srcPre);

    return dwLerp4(dwLerp4(c00, c10, tx), dwLerp4(c01, c11, tx), ty);
}

__device__ inline float dwCatmull(float t)
{
    float a = fabsf(t);
    if (a < 1.0f) return  1.5f * a * a * a - 2.5f * a * a + 1.0f;
    if (a < 2.0f) return -0.5f * a * a * a + 2.5f * a * a - 4.0f * a + 2.0f;
    return 0.0f;
}

__device__ inline float4 dwSampleBicubic(const float4 *src,
                                         float sx, float sy,
                                         int W, int H, int ox, int oy, int stride,
                                         int wrapX, int srcPre)
{
    float fx0 = floorf(sx);
    float fy0 = floorf(sy);
    int   x0  = (int)fx0;
    int   y0  = (int)fy0;
    float tx  = sx - fx0;
    float ty  = sy - fy0;

    float4 acc = dwZero4();
    float  wsum = 0.0f;

    for (int j = -1; j <= 2; j++)
    {
        float wy = dwCatmull((float)j - ty);
        for (int i = -1; i <= 2; i++)
        {
            float w = dwCatmull((float)i - tx) * wy;
            if (w == 0.0f) continue;
            float4 c = dwFetchTexel(src, x0 + i, y0 + j, W, H, ox, oy, stride, wrapX, srcPre);
            acc  = dwAdd4(acc, dwScale4(c, w));
            wsum += w;
        }
    }
    if (wsum <= 0.0f) return dwZero4();
    return dwScale4(acc, 1.0f / wsum);
}

// -------------------------------------------------------------------- kernel --
__global__ void domeWarpKernel(const float4 *src,
                               float4 *dst,
                               DwParams p,
                               DwGPUDims d)
{
    const int gx = blockIdx.x * blockDim.x + threadIdx.x;
    const int gy = blockIdx.y * blockDim.y + threadIdx.y;
    if (gx >= d.winW || gy >= d.winH) return;

    const int px = d.winX + gx;
    const int py = d.winY + gy;

    // 0 bilinear, 1 bicubic, 2/3 = 2x2 bilinear/bicubic, 4/5 = 4x4 bilinear/bicubic
    const int  ss      = (d.quality >= 4) ? 4 : ((d.quality >= 2) ? 2 : 1);
    const bool bicubic = (d.quality & 1) != 0;
    const float inv  = 1.0f / (float)ss;
    const float norm = 1.0f / (float)(ss * ss);

    // Input eye rectangle (top-down). Samplers work relative to it, with the
    // buffer origin of its bottom row passed alongside.
    int ex0, ey0, ew, eh;
    dwInputRect(p, d.srcW, d.srcH, &ex0, &ey0, &ew, &eh);
    const int   eyeBufY0 = d.srcH - ey0 - eh;
    const float eyeTopY  = (float)(ey0 + eh - 1);

    // OFX buffers run bottom-up; the core works top-down.
    const float fxLeft = (float)px;
    const float fyTop  = (float)(d.dstH - 1 - py);

    float4 acc = dwZero4();

    for (int j = 0; j < ss; j++)
    for (int i = 0; i < ss; i++)
    {
        const float ox = fxLeft + ((float)i + 0.5f) * inv - 0.5f;
        const float oy = fyTop  + ((float)j + 0.5f) * inv - 0.5f;

        DwMap m = dwMapPixel(p, ox, oy, d.dstW, d.dstH);

        float4 c = dwZero4();
        if (m.valid != 0)
        {
            const float sxImg = m.srcX - (float)ex0;
            const float syImg = eyeTopY - m.srcY;
            c = bicubic
                  ? dwSampleBicubic(src, sxImg, syImg, ew, eh, ex0, eyeBufY0,
                                    d.srcStride, m.wrapX, d.srcPre)
                  : dwSampleBilinear(src, sxImg, syImg, ew, eh, ex0, eyeBufY0,
                                     d.srcStride, m.wrapX, d.srcPre);
        }
        else if (d.oobOpaque != 0)
        {
            c.w = 1.0f;
        }

        if (m.guideSrc > 0.0f)
        {
            const float g = m.guideSrc;
            c.x = c.x * (1.0f - g) + 0.12f * g;
            c.y = c.y * (1.0f - g) + 0.35f * g;
            c.z = c.z * (1.0f - g) + 1.00f * g;
            c.w = c.w * (1.0f - g) + g;
        }
        if (m.guideDome > 0.0f)
        {
            const float g = m.guideDome;
            c.x = c.x * (1.0f - g) + 0.20f * g;
            c.y = c.y * (1.0f - g) + 0.80f * g;
            c.z = c.z * (1.0f - g) + 1.00f * g;
            c.w = c.w * (1.0f - g) + g;
        }

        if (m.mask < 1.0f) c = dwScale4(c, m.mask);

        acc = dwAdd4(acc, c);
    }

    acc = dwScale4(acc, norm);

    if (d.srcPre == 0)
    {
        // hand straight alpha back to the host
        if (acc.w > 1e-6f)
        {
            const float ia = 1.0f / acc.w;
            acc.x *= ia; acc.y *= ia; acc.z *= ia;
        }
        else
        {
            acc.x = 0.0f; acc.y = 0.0f; acc.z = 0.0f;
        }
    }

    dst[(size_t)py * (size_t)d.dstStride + (size_t)px] = acc;
}

// -------------------------------------------------------------------- launch --
int DomeWarpRunCuda(void *pCudaStream,
                    const void *srcBuffer,
                    void *dstBuffer,
                    const DwParams *params,
                    const DwGPUDims *dims,
                    const char **msg)
{
    if (!srcBuffer || !dstBuffer || !params || !dims)
    {
        if (msg) *msg = "null CUDA buffer or parameter block";
        return 1;
    }
    if (dims->winW <= 0 || dims->winH <= 0) return 0;

    cudaStream_t stream = (cudaStream_t)pCudaStream;

    const dim3 block(16, 16, 1);
    const dim3 grid((dims->winW + block.x - 1) / block.x,
                    (dims->winH + block.y - 1) / block.y,
                    1);

    domeWarpKernel<<<grid, block, 0, stream>>>(
        (const float4 *)srcBuffer,
        (float4 *)dstBuffer,
        *params,
        *dims);

    // The host owns the stream, so do not synchronise here; just check that the
    // launch itself was accepted.
    cudaError_t err = cudaGetLastError();
    if (err != cudaSuccess)
    {
        if (msg) *msg = cudaGetErrorString(err);
        return 2;
    }
    return 0;
}
