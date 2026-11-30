// ============================================================================
//  DomeWarpKernel.metal
//
//  The build concatenates DomeWarpCore.h ahead of this file and embeds the
//  result as a string, so there is no #include here and no second copy of the
//  geometry. dwMapPixel below is literally the same function the CPU path and
//  the unit tests run.
// ============================================================================

#include <metal_stdlib>
using namespace metal;

// ------------------------------------------------------------------ sampling --
static inline float4 dwFetchTexel(device const float4 *src,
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
        x = clamp(x, 0, W - 1);
    }
    y = clamp(y, 0, H - 1);

    float4 c = src[(y + oy) * stride + (x + ox)];

    // Filtering across an alpha edge is only correct on premultiplied values.
    if (srcPre == 0) { c.rgb *= c.a; }
    return c;
}

static inline float4 dwSampleBilinear(device const float4 *src,
                                      float sx, float sy,
                                      int W, int H, int ox, int oy, int stride,
                                      int wrapX, int srcPre)
{
    float fx0 = floor(sx);
    float fy0 = floor(sy);
    int   x0  = int(fx0);
    int   y0  = int(fy0);
    float tx  = sx - fx0;
    float ty  = sy - fy0;

    float4 c00 = dwFetchTexel(src, x0,     y0,     W, H, ox, oy, stride, wrapX, srcPre);
    float4 c10 = dwFetchTexel(src, x0 + 1, y0,     W, H, ox, oy, stride, wrapX, srcPre);
    float4 c01 = dwFetchTexel(src, x0,     y0 + 1, W, H, ox, oy, stride, wrapX, srcPre);
    float4 c11 = dwFetchTexel(src, x0 + 1, y0 + 1, W, H, ox, oy, stride, wrapX, srcPre);

    return mix(mix(c00, c10, tx), mix(c01, c11, tx), ty);
}

static inline float dwCatmull(float t)
{
    float a = fabs(t);
    if (a < 1.0f) return  1.5f * a * a * a - 2.5f * a * a + 1.0f;
    if (a < 2.0f) return -0.5f * a * a * a + 2.5f * a * a - 4.0f * a + 2.0f;
    return 0.0f;
}

static inline float4 dwSampleBicubic(device const float4 *src,
                                     float sx, float sy,
                                     int W, int H, int ox, int oy, int stride,
                                     int wrapX, int srcPre)
{
    float fx0 = floor(sx);
    float fy0 = floor(sy);
    int   x0  = int(fx0);
    int   y0  = int(fy0);
    float tx  = sx - fx0;
    float ty  = sy - fy0;

    float4 acc = float4(0.0f);
    float  wsum = 0.0f;

    for (int j = -1; j <= 2; j++)
    {
        float wy = dwCatmull(float(j) - ty);
        for (int i = -1; i <= 2; i++)
        {
            float w = dwCatmull(float(i) - tx) * wy;
            if (w == 0.0f) continue;
            acc  += dwFetchTexel(src, x0 + i, y0 + j, W, H, ox, oy, stride, wrapX, srcPre) * w;
            wsum += w;
        }
    }
    if (wsum <= 0.0f) return float4(0.0f);
    return acc / wsum;
}

// -------------------------------------------------------------------- kernel --
kernel void domeWarpKernel(device const float4 *src [[buffer(0)]],
                           device       float4 *dst [[buffer(1)]],
                           constant DwParams   &pIn [[buffer(2)]],
                           constant DwGPUDims  &d   [[buffer(3)]],
                           uint2 gid [[thread_position_in_grid]])
{
    if (int(gid.x) >= d.winW || int(gid.y) >= d.winH) return;

    const int px = d.winX + int(gid.x);
    const int py = d.winY + int(gid.y);

    // dwMapPixel takes its parameters by value; copy out of constant space.
    DwParams p = pIn;

    // 0 bilinear, 1 bicubic, 2/3 = 2x2 bilinear/bicubic, 4/5 = 4x4 bilinear/bicubic
    const int  ss      = (d.quality >= 4) ? 4 : ((d.quality >= 2) ? 2 : 1);
    const bool bicubic = (d.quality & 1) != 0;
    const float inv  = 1.0f / float(ss);
    const float norm = 1.0f / float(ss * ss);

    // Input eye rectangle (top-down). Samplers work relative to it, with the
    // buffer origin of its bottom row passed alongside.
    int ex0, ey0, ew, eh;
    dwInputRect(p, d.srcW, d.srcH, &ex0, &ey0, &ew, &eh);
    const int   eyeBufY0 = d.srcH - ey0 - eh;
    const float eyeTopY  = float(ey0 + eh - 1);

    // OFX buffers run bottom-up; the core works top-down.
    const float fxLeft = float(px);
    const float fyTop  = float(d.dstH - 1 - py);

    float4 acc = float4(0.0f);

    for (int j = 0; j < ss; j++)
    for (int i = 0; i < ss; i++)
    {
        const float ox = fxLeft + (float(i) + 0.5f) * inv - 0.5f;
        const float oy = fyTop  + (float(j) + 0.5f) * inv - 0.5f;

        DwMap m = dwMapPixel(p, ox, oy, d.dstW, d.dstH);

        float4 c = float4(0.0f);
        if (m.valid != 0)
        {
            const float sxImg = m.srcX - float(ex0);
            const float syImg = eyeTopY - m.srcY;
            c = bicubic
                  ? dwSampleBicubic(src, sxImg, syImg, ew, eh, ex0, eyeBufY0,
                                    d.srcStride, m.wrapX, d.srcPre)
                  : dwSampleBilinear(src, sxImg, syImg, ew, eh, ex0, eyeBufY0,
                                     d.srcStride, m.wrapX, d.srcPre);
        }
        else if (d.oobOpaque != 0)
        {
            c.a = 1.0f;
        }

        if (m.guideSrc > 0.0f)
        {
            const float g = m.guideSrc;
            c.rgb = c.rgb * (1.0f - g) + float3(0.12f, 0.35f, 1.0f) * g;
            c.a   = c.a   * (1.0f - g) + g;
        }
        if (m.guideDome > 0.0f)
        {
            const float g = m.guideDome;
            c.rgb = c.rgb * (1.0f - g) + float3(0.20f, 0.80f, 1.0f) * g;
            c.a   = c.a   * (1.0f - g) + g;
        }

        if (m.mask < 1.0f) c *= m.mask;

        acc += c;
    }

    acc *= norm;

    if (d.srcPre == 0)
    {
        // hand straight alpha back to the host
        if (acc.a > 1e-6f) acc.rgb /= acc.a;
        else               acc.rgb = float3(0.0f);
    }

    dst[py * d.dstStride + px] = acc;
}
