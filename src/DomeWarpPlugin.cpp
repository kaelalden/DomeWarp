// ============================================================================
//  DomeWarpPlugin.cpp
//  OpenFX host glue for DomeWarpCore. CPU render path.
//
//  The geometry lives entirely in DomeWarpCore.h and is host-agnostic; this
//  file only declares parameters, reads them, and walks pixels.


// Copyright (C) 2026 Kael Alden LLC
//
// This file is part of DomeWarp. DomeWarp is free software: you can
// redistribute it and/or modify it under the terms of the GNU General Public
// License as published by the Free Software Foundation, either version 3 of
// the License, or (at your option) any later version. See the LICENSE file
// in the repository root, or <https://www.gnu.org/licenses/>.
// ============================================================================

#include "ofxsImageEffect.h"
#include "ofxsProcessing.h"
#include "ofxsMultiThread.h"

#include "DomeWarpCore.h"
#include "DomeWarpLog.h"

#ifdef DW_ENABLE_METAL
  #include "DomeWarpMetal.h"
#endif
#ifdef DW_ENABLE_CUDA
  #include "DomeWarpCuda.h"
#endif

#include <cmath>
#include <cstring>
#include <algorithm>
#include <memory>
#include <cstdio>
#include <chrono>

#define kPluginName        "DomeWarp"
#define kPluginGrouping    "Fulldome"
#define kPluginDescription "Spherical reprojection and warp for fulldome production and fisheye effects."
#define kPluginIdentifier  "com.kaelalden.DomeWarp"
#ifndef DW_PLUGIN_VERSION_MAJOR
  #define DW_PLUGIN_VERSION_MAJOR 0
#endif
#ifndef DW_PLUGIN_VERSION_MINOR
  #define DW_PLUGIN_VERSION_MINOR 0
#endif
#define kPluginVersionMajor DW_PLUGIN_VERSION_MAJOR
#define kPluginVersionMinor DW_PLUGIN_VERSION_MINOR


// The Support library returns parameter values through out-parameters.
static inline int    pGet(OFX::ChoiceParam  *p, double t) { int v = 0;      p->getValueAtTime(t, v); return v; }
static inline double pGet(OFX::DoubleParam  *p, double t) { double v = 0.0; p->getValueAtTime(t, v); return v; }
static inline bool   pGet(OFX::BooleanParam *p, double t) { bool v = false; p->getValueAtTime(t, v); return v; }

namespace
{
    struct DwLoadBanner
    {
        DwLoadBanner()
        {
            // DW_BUILD_TAG is what the post-install check greps for, so it
            // must actually be referenced or the linker may drop it.
            dwTrace("[DomeWarp] ===== binary loaded, %s, plugin v%d.%d =====\n",
                  DW_BUILD_TAG, kPluginVersionMajor, kPluginVersionMinor);
        }
    };
    static DwLoadBanner sDwLoadBanner;
}

// ---------------------------------------------------------------- processor --
// Operates on raw float4 buffers in exactly the layout the Metal kernel sees:
// bottom-up rows, stride in float4 units, origin at the bounds corner. Fed
// either from OFX host memory or from a Metal buffer's contents, so there is
// only ever one CPU implementation to keep in step with the GPU one.
class DomeWarpProcessor : public OFX::ImageProcessor
{
public:
    explicit DomeWarpProcessor(OFX::ImageEffect &instance)
        : OFX::ImageProcessor(instance)
        , _srcPtr(0), _dstPtr(0)
        , _srcW(0), _srcH(0), _srcStride(0)
        , _dstW(0), _dstH(0), _dstStride(0)
        , _dstX1(0), _dstY1(0)
        , _eyeX0(0), _eyeBufY0(0), _eyeW(0), _eyeH(0), _eyeTopY(0.0f)
        , _quality(0), _oobOpaque(0), _srcPre(false)
    {
        _params = dwDefaultParams();
    }

    void setBuffers(const float *src, int srcW, int srcH, int srcStride,
                    float *dst, int dstW, int dstH, int dstStride,
                    int dstX1, int dstY1)
    {
        _srcPtr = src; _srcW = srcW; _srcH = srcH; _srcStride = srcStride;
        _dstPtr = dst; _dstW = dstW; _dstH = dstH; _dstStride = dstStride;
        _dstX1 = dstX1; _dstY1 = dstY1;
        prepareEye();
    }

    void setParams(const DwParams &p)  { _params = p; prepareEye(); }
    void setQuality(int q)             { _quality = q; }
    void setOutsideOpaque(int b)       { _oobOpaque = b; }
    void setSrcPreMultiplied(bool b)   { _srcPre = b; }

    void multiThreadProcessImages(OfxRectI window);

private:
    // Input eye rectangle (the whole frame unless a stereo layout is in use),
    // resolved once so the per-pixel path only reads it.
    void prepareEye()
    {
        int ex0, ey0, ew, eh;
        dwInputRect(_params, _srcW, _srcH, &ex0, &ey0, &ew, &eh);
        _eyeX0 = ex0; _eyeW = ew; _eyeH = eh;
        _eyeBufY0 = _srcH - ey0 - eh;               // buffer row of the eye's bottom
        _eyeTopY  = (float)(ey0 + eh - 1);
    }

    inline void fetch(int x, int y, int wrapX, float *out) const;
    inline void sampleBilinear(float sx, float sy, int wrapX, float *out) const;
    inline void sampleBicubic(float sx, float sy, int wrapX, float *out) const;

    const float *_srcPtr;
    float       *_dstPtr;
    int _srcW, _srcH, _srcStride;
    int _dstW, _dstH, _dstStride;
    int _dstX1, _dstY1;
    int _eyeX0, _eyeBufY0, _eyeW, _eyeH;
    float _eyeTopY;

    DwParams _params;
    int      _quality;
    int      _oobOpaque;
    bool     _srcPre;
};

// x, y are eye-relative buffer coordinates (bottom-up), matching dwFetchTexel
// in the kernels. The eye is the whole frame unless a stereo layout is in use.
inline void DomeWarpProcessor::fetch(int x, int y, int wrapX, float *out) const
{
    if (wrapX)
    {
        int rx = x % _eyeW;
        if (rx < 0) rx += _eyeW;
        x = rx;
    }
    else
    {
        if (x < 0) x = 0;
        if (x > _eyeW - 1) x = _eyeW - 1;
    }
    if (y < 0) y = 0;
    if (y > _eyeH - 1) y = _eyeH - 1;

    const float *p = _srcPtr + (size_t)(y + _eyeBufY0) * (size_t)_srcStride * 4
                   + (size_t)(x + _eyeX0) * 4;

    if (_srcPre)
    {
        out[0] = p[0]; out[1] = p[1]; out[2] = p[2]; out[3] = p[3];
    }
    else
    {
        // filtering across an alpha edge is only correct on premultiplied values
        out[0] = p[0] * p[3];
        out[1] = p[1] * p[3];
        out[2] = p[2] * p[3];
        out[3] = p[3];
    }
}

inline void DomeWarpProcessor::sampleBilinear(float sx, float sy, int wrapX, float *out) const
{
    const float fx0 = std::floor(sx), fy0 = std::floor(sy);
    const int   x0  = (int)fx0,       y0  = (int)fy0;
    const float tx  = sx - fx0,       ty  = sy - fy0;

    float c00[4], c10[4], c01[4], c11[4];
    fetch(x0,     y0,     wrapX, c00);
    fetch(x0 + 1, y0,     wrapX, c10);
    fetch(x0,     y0 + 1, wrapX, c01);
    fetch(x0 + 1, y0 + 1, wrapX, c11);

    for (int c = 0; c < 4; c++)
    {
        const float a = c00[c] + (c10[c] - c00[c]) * tx;
        const float b = c01[c] + (c11[c] - c01[c]) * tx;
        out[c] = a + (b - a) * ty;
    }
}

static inline float dwCatmullCPU(float t)
{
    const float a = std::fabs(t);
    if (a < 1.0f) return  1.5f * a * a * a - 2.5f * a * a + 1.0f;
    if (a < 2.0f) return -0.5f * a * a * a + 2.5f * a * a - 4.0f * a + 2.0f;
    return 0.0f;
}

inline void DomeWarpProcessor::sampleBicubic(float sx, float sy, int wrapX, float *out) const
{
    const float fx0 = std::floor(sx), fy0 = std::floor(sy);
    const int   x0  = (int)fx0,       y0  = (int)fy0;
    const float tx  = sx - fx0,       ty  = sy - fy0;

    float acc[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float wsum = 0.0f;

    for (int j = -1; j <= 2; j++)
    {
        const float wy = dwCatmullCPU((float)j - ty);
        for (int i = -1; i <= 2; i++)
        {
            const float w = dwCatmullCPU((float)i - tx) * wy;
            if (w == 0.0f) continue;
            float c[4];
            fetch(x0 + i, y0 + j, wrapX, c);
            for (int k = 0; k < 4; k++) acc[k] += c[k] * w;
            wsum += w;
        }
    }
    if (wsum <= 0.0f) { out[0] = out[1] = out[2] = out[3] = 0.0f; return; }
    for (int k = 0; k < 4; k++) out[k] = acc[k] / wsum;
}

void DomeWarpProcessor::multiThreadProcessImages(OfxRectI window)
{
    if (!_srcPtr || !_dstPtr) return;

    // 0 bilinear, 1 bicubic, 2/3 = 2x2 bilinear/bicubic, 4/5 = 4x4 bilinear/bicubic
    const int  ss      = (_quality >= 4) ? 4 : ((_quality >= 2) ? 2 : 1);
    const bool bicubic = (_quality & 1) != 0;
    const float inv  = 1.0f / (float)ss;
    const float norm = 1.0f / (float)(ss * ss);

    for (int y = window.y1; y < window.y2; y++)
    {
        if (_effect.abort()) break;

        const int by = y - _dstY1;                 // buffer row, bottom-up
        if (by < 0 || by >= _dstH) continue;

        float *dstRow = _dstPtr + (size_t)by * (size_t)_dstStride * 4;

        // OFX buffers run bottom-up; the core works top-down.
        const float fyTop = (float)(_dstH - 1 - by);

        for (int x = window.x1; x < window.x2; x++)
        {
            const int bx = x - _dstX1;
            if (bx < 0 || bx >= _dstW) continue;

            const float fxLeft = (float)bx;
            float acc[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

            for (int j = 0; j < ss; j++)
            for (int i = 0; i < ss; i++)
            {
                const float ox = fxLeft + ((float)i + 0.5f) * inv - 0.5f;
                const float oy = fyTop  + ((float)j + 0.5f) * inv - 0.5f;

                DwMap m = dwMapPixel(_params, ox, oy, _dstW, _dstH);

                float px[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                if (m.valid)
                {
                    const float sxImg = m.srcX - (float)_eyeX0;
                    const float syImg = _eyeTopY - m.srcY;
                    if (bicubic) sampleBicubic(sxImg, syImg, m.wrapX, px);
                    else         sampleBilinear(sxImg, syImg, m.wrapX, px);
                }
                else if (_oobOpaque)
                {
                    px[3] = 1.0f;
                }

                if (m.guideSrc > 0.0f)
                {
                    const float g = m.guideSrc;
                    px[0] = px[0] * (1.0f - g) + 0.12f * g;
                    px[1] = px[1] * (1.0f - g) + 0.35f * g;
                    px[2] = px[2] * (1.0f - g) + 1.00f * g;
                    px[3] = px[3] * (1.0f - g) + g;
                }
                if (m.guideDome > 0.0f)
                {
                    const float g = m.guideDome;
                    px[0] = px[0] * (1.0f - g) + 0.20f * g;
                    px[1] = px[1] * (1.0f - g) + 0.80f * g;
                    px[2] = px[2] * (1.0f - g) + 1.00f * g;
                    px[3] = px[3] * (1.0f - g) + g;
                }

                if (m.mask < 1.0f)
                    for (int c = 0; c < 4; c++) px[c] *= m.mask;

                for (int c = 0; c < 4; c++) acc[c] += px[c];
            }

            for (int c = 0; c < 4; c++) acc[c] *= norm;

            float *out = dstRow + (size_t)bx * 4;
            if (_srcPre)
            {
                out[0] = acc[0]; out[1] = acc[1]; out[2] = acc[2]; out[3] = acc[3];
            }
            else
            {
                const float a = acc[3];
                if (a > 1e-6f)
                {
                    out[0] = acc[0] / a; out[1] = acc[1] / a; out[2] = acc[2] / a;
                }
                else
                {
                    out[0] = 0.0f; out[1] = 0.0f; out[2] = 0.0f;
                }
                out[3] = a;
            }
        }
    }
}

// -------------------------------------------------------------- the effect --
class DomeWarpPlugin : public OFX::ImageEffect
{
public:
    explicit DomeWarpPlugin(OfxImageEffectHandle handle);
    virtual void render(const OFX::RenderArguments &args);
    virtual void changedParam(const OFX::InstanceChangedArgs &args,
                              const std::string &paramName);

private:
    DwParams gather(double t);
    void     updateEnabledState(double t);

    OFX::Clip *_dstClip;
    OFX::Clip *_srcClip;

    OFX::ChoiceParam  *_inProj, *_inFishMap, *_inCircleFit, *_equiOrient;
    OFX::ChoiceParam  *_inStereo, *_inEye;
    OFX::DoubleParam  *_inFov, *_inScale, *_inTransX, *_inTransY;
    OFX::DoubleParam  *_warpAmt;   OFX::ChoiceParam *_warpMode;
    OFX::DoubleParam  *_tiltX, *_panY, *_rollZ;
    OFX::DoubleParam  *_offX, *_offY, *_offZ;
    OFX::ChoiceParam  *_outProj, *_outFishMap;
    OFX::DoubleParam  *_outFov, *_outZoom, *_par;
    OFX::DoubleParam  *_outRot, *_rotOffX, *_rotOffY;
    OFX::BooleanParam *_flipH, *_flipV;
    OFX::BooleanParam *_maskOn, *_guidesOn;
    OFX::DoubleParam  *_maskSoft, *_guideStep, *_guideWidth;
    OFX::ChoiceParam  *_guideMode, *_quality, *_oobMode;
};

DomeWarpPlugin::DomeWarpPlugin(OfxImageEffectHandle handle)
    : OFX::ImageEffect(handle)
{
    _dstClip = fetchClip(kOfxImageEffectOutputClipName);
    _srcClip = fetchClip(kOfxImageEffectSimpleSourceClipName);

    _inProj      = fetchChoiceParam("inProj");
    _inFishMap   = fetchChoiceParam("inFishMap");
    _equiOrient  = fetchChoiceParam("equiOrient");
    _inStereo    = fetchChoiceParam("inStereo");
    _inEye       = fetchChoiceParam("inEye");
    _inFov       = fetchDoubleParam("inFov");
    _inCircleFit = fetchChoiceParam("inCircleFit");
    _inScale     = fetchDoubleParam("inScale");
    _inTransX    = fetchDoubleParam("inTransX");
    _inTransY    = fetchDoubleParam("inTransY");

    _warpAmt     = fetchDoubleParam("warpAmt");
    _warpMode    = fetchChoiceParam("warpMode");

    _tiltX       = fetchDoubleParam("tiltX");
    _panY        = fetchDoubleParam("panY");
    _rollZ       = fetchDoubleParam("rollZ");
    _offX        = fetchDoubleParam("offX");
    _offY        = fetchDoubleParam("offY");
    _offZ        = fetchDoubleParam("offZ");

    _outProj     = fetchChoiceParam("outProj");
    _outFishMap  = fetchChoiceParam("outFishMap");
    _outFov      = fetchDoubleParam("outFov");
    _outZoom     = fetchDoubleParam("outZoom");
    _outRot      = fetchDoubleParam("outRot");
    _rotOffX     = fetchDoubleParam("rotOffX");
    _rotOffY     = fetchDoubleParam("rotOffY");
    _flipH       = fetchBooleanParam("flipH");
    _flipV       = fetchBooleanParam("flipV");
    _par         = fetchDoubleParam("par");

    _maskOn      = fetchBooleanParam("maskOn");
    _maskSoft    = fetchDoubleParam("maskSoft");
    _guidesOn    = fetchBooleanParam("guidesOn");
    _guideMode   = fetchChoiceParam("guideMode");
    _guideStep   = fetchDoubleParam("guideStep");
    _guideWidth  = fetchDoubleParam("guideWidth");
    _quality     = fetchChoiceParam("quality");
    _oobMode     = fetchChoiceParam("oobMode");

    updateEnabledState(0.0);
}

// Grey out controls that cannot affect the current projection choice.
void DomeWarpPlugin::updateEnabledState(double t)
{
    const int ip = pGet(_inProj, t);
    const int op = pGet(_outProj, t);

    const bool inFish   = (ip == DW_PROJ_FISH);
    const bool outFish  = (op == DW_PROJ_FISH);
    const bool inEqui   = (ip == DW_PROJ_EQUI || ip == DW_PROJ_EQUIFIT);
    const bool outEqui  = (op == DW_PROJ_EQUI || op == DW_PROJ_EQUIFIT);
    const bool inCircle = inFish || (ip == DW_PROJ_SPHERE);

    _inFishMap->setEnabled(inFish);
    _outFishMap->setEnabled(outFish);
    _equiOrient->setEnabled(inEqui || outEqui);

    // Stereo packing only applies to an equirect input; the eye choice only
    // matters once a stereo layout is picked.
    _inStereo->setEnabled(inEqui);
    _inEye->setEnabled(inEqui && pGet(_inStereo, t) != DW_STEREO_MONO);

    // Sphere-map is always 360 and equirect FOV is implied, so the FOV and
    // circle-fit controls are inert for those projections.
    _inCircleFit->setEnabled(inCircle);
    _inFov->setEnabled(inFish || ip == DW_PROJ_2D);
    _outFov->setEnabled(outFish || op == DW_PROJ_2D);
}

void DomeWarpPlugin::changedParam(const OFX::InstanceChangedArgs &args,
                                  const std::string &paramName)
{
    if (paramName == "inProj" || paramName == "outProj" || paramName == "inStereo")
        updateEnabledState(args.time);
}

DwParams DomeWarpPlugin::gather(double t)
{
    DwParams p = dwDefaultParams();

    p.inProj      = pGet(_inProj, t);
    p.inFishMap   = pGet(_inFishMap, t);
    p.inFovDeg    = (float)pGet(_inFov, t);
    p.inCircleFit = pGet(_inCircleFit, t);
    p.inScale     = (float)pGet(_inScale, t);
    p.inTransX    = (float)pGet(_inTransX, t);
    p.inTransY    = (float)pGet(_inTransY, t);
    p.equiOrient  = pGet(_equiOrient, t);
    p.inStereo    = pGet(_inStereo, t);
    p.inEye       = pGet(_inEye, t);

    p.warpAmt     = (float)pGet(_warpAmt, t);
    p.warpMode    = pGet(_warpMode, t);

    p.tiltXDeg    = (float)pGet(_tiltX, t);
    p.panYDeg     = (float)pGet(_panY, t);
    p.rollZDeg    = (float)pGet(_rollZ, t);
    p.offX        = (float)pGet(_offX, t);
    p.offY        = (float)pGet(_offY, t);
    p.offZ        = (float)pGet(_offZ, t);

    p.outProj     = pGet(_outProj, t);
    p.outFishMap  = pGet(_outFishMap, t);
    p.outFovDeg   = (float)pGet(_outFov, t);
    p.outZoom     = (float)pGet(_outZoom, t);
    p.outRotDeg   = (float)pGet(_outRot, t);
    p.rotOffX     = (float)pGet(_rotOffX, t);
    p.rotOffY     = (float)pGet(_rotOffY, t);
    p.flipH       = pGet(_flipH, t) ? 1 : 0;
    p.flipV       = pGet(_flipV, t) ? 1 : 0;
    p.par         = (float)pGet(_par, t);

    p.maskOn       = pGet(_maskOn, t) ? 1 : 0;
    p.maskSoft     = (float)pGet(_maskSoft, t);
    p.guidesOn     = pGet(_guidesOn, t) ? 1 : 0;
    p.guideMode    = pGet(_guideMode, t);
    p.guideStepDeg = (float)pGet(_guideStep, t);
    p.guideWidth   = (float)pGet(_guideWidth, t);

    // fitMode is fixed; the Zoom To Fit control was removed.
    p.fitMode = DW_FIT_FIT;

    return p;
}

void DomeWarpPlugin::render(const OFX::RenderArguments &args)
{
    std::unique_ptr<OFX::Image> dst(_dstClip->fetchImage(args.time));
    if (!dst.get()) return;

    if (dst->getPixelDepth() != OFX::eBitDepthFloat ||
        dst->getPixelComponents() != OFX::ePixelComponentRGBA)
    {
        OFX::throwSuiteStatusException(kOfxStatErrImageFormat);
        return;
    }

    std::unique_ptr<OFX::Image> src(_srcClip->fetchImage(args.time));
    if (!src.get()) return;

    if (src->getPixelDepth() != dst->getPixelDepth() ||
        src->getPixelComponents() != dst->getPixelComponents())
    {
        OFX::throwSuiteStatusException(kOfxStatErrImageFormat);
        return;
    }

    const DwParams params = gather(args.time);
    const int  quality    = pGet(_quality, args.time);
    const int  oobOpaque  = (pGet(_oobMode, args.time) == 1) ? 1 : 0;
    const bool srcPre     = (_srcClip->getPreMultiplication() == OFX::eImagePreMultiplied);

    const OfxRectI sB = src->getBounds();
    const OfxRectI dB = dst->getBounds();

    dwTrace("[DomeWarp] render: cuda=%d oclE=%d oclQ=%p stream=%p win=%dx%d\n", (int)args.isEnabledCudaRender, (int)args.isEnabledOpenCLRender, args.pOpenCLCmdQ, args.pCudaStream, args.renderWindow.x2 - args.renderWindow.x1, args.renderWindow.y2 - args.renderWindow.y1);
#if defined(DW_ENABLE_METAL) || defined(DW_ENABLE_CUDA)
    // Shared by every GPU path: float4 RGBA, bottom-up rows, stride in float4
    // units, origin at the bounds corner.
    DwGPUDims d;
    d.dstW = dB.x2 - dB.x1;
    d.dstH = dB.y2 - dB.y1;
    d.srcW = sB.x2 - sB.x1;
    d.srcH = sB.y2 - sB.y1;
    {
        const int dstRBg = dst->getRowBytes();
        const int srcRBg = src->getRowBytes();
        d.dstStride = (dstRBg > 0) ? (dstRBg / 16) : d.dstW;   // float4 = 16 bytes
        d.srcStride = (srcRBg > 0) ? (srcRBg / 16) : d.srcW;
    }
    d.winX = args.renderWindow.x1 - dB.x1;
    d.winY = args.renderWindow.y1 - dB.y1;
    d.winW = args.renderWindow.x2 - args.renderWindow.x1;
    d.winH = args.renderWindow.y2 - args.renderWindow.y1;
    d.quality   = quality;
    d.oobOpaque = oobOpaque;
    d.srcPre    = srcPre ? 1 : 0;
    d._pad      = 0;
#endif

#ifdef DW_ENABLE_METAL
    if (args.isEnabledMetalRender && args.pMetalCmdQ)
    {
        const char *msg = "unknown Metal failure";
        const int rc = DomeWarpRunMetal(args.pMetalCmdQ,
                                        src->getPixelData(),
                                        dst->getPixelData(),
                                        &params, &d, 0, &msg);
        if (rc != 0)
        {
            dwLog("[DomeWarp] Metal render failed: %s\n", msg);
            OFX::throwSuiteStatusException(kOfxStatFailed);
        }
        return;
    }
#endif

#ifdef DW_ENABLE_CUDA
    if (args.isEnabledCudaRender)
    {
        // Under CUDA, getPixelData() hands back a device pointer, so there is
        // no CPU fallback available from this point.
        const char *msg = "unknown CUDA failure";
        const int rc = DomeWarpRunCuda(args.pCudaStream,
                                       src->getPixelData(),
                                       dst->getPixelData(),
                                       &params, &d, &msg);
        if (rc != 0)
        {
            dwLog("[DomeWarp] CUDA render failed: %s\n", msg);
            OFX::throwSuiteStatusException(kOfxStatFailed);
        }
        return;
    }
#endif

    const int srcRB = src->getRowBytes();
    const int dstRB = dst->getRowBytes();
    if ((srcRB % 16) != 0 || (dstRB % 16) != 0)
        dwLog("[DomeWarp] warning: rowBytes not a multiple of 16 (src=%d dst=%d)\n",
              srcRB, dstRB);

    DomeWarpProcessor proc(*this);
    proc.setDstImg(dst.get());
    proc.setBuffers((const float *)src->getPixelData(),
                    sB.x2 - sB.x1, sB.y2 - sB.y1,
                    (srcRB > 0) ? (srcRB / 16) : (sB.x2 - sB.x1),
                    (float *)dst->getPixelData(),
                    dB.x2 - dB.x1, dB.y2 - dB.y1,
                    (dstRB > 0) ? (dstRB / 16) : (dB.x2 - dB.x1),
                    dB.x1, dB.y1);
    proc.setRenderWindow(args.renderWindow);
    proc.setParams(params);
    proc.setQuality(quality);
    proc.setOutsideOpaque(oobOpaque);
    proc.setSrcPreMultiplied(srcPre);
    proc.process();
}

// -------------------------------------------------------------- the factory --
class DomeWarpFactory : public OFX::PluginFactoryHelper<DomeWarpFactory>
{
public:
    DomeWarpFactory()
        : OFX::PluginFactoryHelper<DomeWarpFactory>(
              kPluginIdentifier, kPluginVersionMajor, kPluginVersionMinor) {}

    virtual void describe(OFX::ImageEffectDescriptor &desc);
    virtual void describeInContext(OFX::ImageEffectDescriptor &desc, OFX::ContextEnum context);
    virtual OFX::ImageEffect *createInstance(OfxImageEffectHandle handle, OFX::ContextEnum context);
};

void DomeWarpFactory::describe(OFX::ImageEffectDescriptor &desc)
{
    desc.setLabels(kPluginName, kPluginName, kPluginName);
    desc.setPluginGrouping(kPluginGrouping);
    desc.setPluginDescription(kPluginDescription);

    desc.addSupportedContext(OFX::eContextFilter);
    desc.addSupportedContext(OFX::eContextGeneral);
    desc.addSupportedBitDepth(OFX::eBitDepthFloat);

    desc.setSingleInstance(false);
    desc.setHostFrameThreading(false);
    desc.setSupportsMultiResolution(false);
    // A warp reads far outside its output tile, so tiling must be off.
    desc.setSupportsTiles(false);
    desc.setTemporalClipAccess(false);
    desc.setRenderTwiceAlways(false);
    {
        const OFX::ImageEffectHostDescription *h = OFX::getImageEffectHostDescription();
        dwTrace("[DomeWarp] host=%s cudaRender=%d cudaStream=%d\n",
              h ? h->hostName.c_str() : "(null)",
              h ? (int)h->supportsCudaRender : -1,
              h ? (int)h->supportsCudaStream : -1);
    }
    desc.setSupportsMultipleClipPARs(false);

#ifdef DW_ENABLE_METAL
    desc.setSupportsMetalRender(true);
#endif
#ifdef DW_ENABLE_CUDA
    // Marker verified by cmake/VerifyCudaPath.cmake. The kernel compiles even
    // when DW_ENABLE_CUDA never reaches this file, so the only reliable proof
    // that the CUDA branch survived the preprocessor is finding it in the
    // built binary.
    dwTrace("[DomeWarp] DomeWarpCuda:enabled\n");
    desc.setSupportsCudaRender(true);
    desc.setSupportsCudaStream(true);
#endif
}

// ---- small helpers to keep the parameter block readable ---------------------
static OFX::DoubleParamDescriptor *mkDouble(
    OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page,
    OFX::GroupParamDescriptor *group,
    const char *name, const char *label, double def,
    double lo, double hi, double dlo, double dhi)
{
    OFX::DoubleParamDescriptor *p = desc.defineDoubleParam(name);
    p->setLabels(label, label, label);
    p->setDefault(def);
    p->setRange(lo, hi);
    p->setDisplayRange(dlo, dhi);
    p->setAnimates(true);
    if (group) p->setParent(*group); else page->addChild(*p);
    return p;
}

static OFX::BooleanParamDescriptor *mkBool(
    OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page,
    OFX::GroupParamDescriptor *group,
    const char *name, const char *label, bool def)
{
    OFX::BooleanParamDescriptor *p = desc.defineBooleanParam(name);
    p->setLabels(label, label, label);
    p->setDefault(def);
    p->setAnimates(true);
    if (group) p->setParent(*group); else page->addChild(*p);
    return p;
}

// Angle parameters: no practical limit, so they can be automated through any
// number of turns. eDoubleTypeAngle asks the host for a rotary control rather
// than a bounded slider. setRange must come before setDisplayRange, because
// setting the range resets the display range.
static OFX::DoubleParamDescriptor *mkAngle(
    OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page,
    OFX::GroupParamDescriptor *group,
    const char *name, const char *label, double def,
    double displaySpan, double increment)
{
    OFX::DoubleParamDescriptor *p = desc.defineDoubleParam(name);
    p->setLabels(label, label, label);
    p->setDoubleType(OFX::eDoubleTypeAngle);
    p->setDefault(def);
    // Hard range is effectively unlimited so the value can be automated through
    // any number of turns. The display range is only what the slider spans; a
    // wide slider trades away all its resolution, so keep it tight and let
    // larger values be typed or keyframed.
    p->setRange(-1.0e6, 1.0e6);
    p->setDisplayRange(-displaySpan, displaySpan);
    p->setIncrement(increment);
    p->setDigits(2);
    p->setAnimates(true);
    if (group) p->setParent(*group); else page->addChild(*p);
    return p;
}

// Unbounded distance parameter: the slider covers the useful span, typed and
// keyframed values are not limited to it.
static OFX::DoubleParamDescriptor *mkUnbounded(
    OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page,
    OFX::GroupParamDescriptor *group,
    const char *name, const char *label, double def,
    double displaySpan, double increment)
{
    OFX::DoubleParamDescriptor *p = desc.defineDoubleParam(name);
    p->setLabels(label, label, label);
    p->setDefault(def);
    p->setRange(-1.0e6, 1.0e6);
    p->setDisplayRange(-displaySpan, displaySpan);
    p->setIncrement(increment);
    p->setDigits(3);
    p->setAnimates(true);
    if (group) p->setParent(*group); else page->addChild(*p);
    return p;
}

static OFX::ChoiceParamDescriptor *mkChoice(
    OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page,
    OFX::GroupParamDescriptor *group,
    const char *name, const char *label, int def)
{
    OFX::ChoiceParamDescriptor *p = desc.defineChoiceParam(name);
    p->setLabels(label, label, label);
    p->setDefault(def);
    p->setAnimates(false);
    if (group) p->setParent(*group); else page->addChild(*p);
    return p;
}

static void addProjectionOptions(OFX::ChoiceParamDescriptor *p)
{
    p->appendOption("None / 2D");
    p->appendOption("Fisheye / Fulldome");
    p->appendOption("Sphere-map");
    p->appendOption("Equirectangular 2:1");
    p->appendOption("Equirectangular 16:9");
}

static void addFishMapOptions(OFX::ChoiceParamDescriptor *p)
{
    p->appendOption("Equidistant");
    p->appendOption("Equisolid Angle");
    p->appendOption("Stereographic");
    p->appendOption("Orthographic");
}

void DomeWarpFactory::describeInContext(OFX::ImageEffectDescriptor &desc, OFX::ContextEnum)
{
    OFX::ClipDescriptor *srcClip = desc.defineClip(kOfxImageEffectSimpleSourceClipName);
    srcClip->addSupportedComponent(OFX::ePixelComponentRGBA);
    srcClip->setTemporalClipAccess(false);
    srcClip->setSupportsTiles(false);
    srcClip->setIsMask(false);

    OFX::ClipDescriptor *dstClip = desc.defineClip(kOfxImageEffectOutputClipName);
    dstClip->addSupportedComponent(OFX::ePixelComponentRGBA);
    dstClip->setSupportsTiles(false);

    OFX::PageParamDescriptor *page = desc.definePageParam("Controls");

    // ================= INPUT (page level) =====================================
    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, 0, "inProj", "Input Projection", DW_PROJ_FISH);
        addProjectionOptions(p);
    }
    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, 0, "inFishMap", "Input Fisheye Mapping", DW_FM_EQUIDIST);
        addFishMapOptions(p);
    }
    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, 0, "equiOrient", "Equirect Orientation", DW_ORIENT_DOME);
        p->appendOption("Fulldome (zenith up, front at bottom)");
        p->appendOption("AE VR Converter (front centred)");
    }
    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, 0, "inStereo", "Equirect Stereo Layout", DW_STEREO_MONO);
        p->appendOption("Mono");
        p->appendOption("Over / Under (top = left eye)");
        p->appendOption("Side by Side (left half = left eye)");
    }
    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, 0, "inEye", "Equirect Eye", 0);
        p->appendOption("Left eye");
        p->appendOption("Right eye");
    }
    mkDouble(desc, page, 0, "inFov", "Input FOV", 180.0, 1.0, 360.0, 1.0, 360.0);
    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, 0, "inCircleFit", "Input Circle Fit", DW_CF_HEIGHT);
        p->appendOption("Fit Height");
        p->appendOption("Fit Width");
        p->appendOption("Fit Diagonal");
    }
    mkDouble(desc, page, 0, "inScale",  "Input Scale",       1.0, 0.01, 10.0, 0.1, 4.0);
    mkDouble(desc, page, 0, "inTransX", "Input Transform X", 0.0, -10.0, 10.0, -2.0, 2.0);
    mkDouble(desc, page, 0, "inTransY", "Input Transform Y", 0.0, -10.0, 10.0, -2.0, 2.0);

    // ================= WARP & DOME (separator) ================================
    OFX::GroupParamDescriptor *gWarp = desc.defineGroupParam("grpWarp");
    gWarp->setLabels("Warp & Dome", "Warp & Dome", "Warp & Dome");
    gWarp->setOpen(true);
    page->addChild(*gWarp);

    mkDouble(desc, page, gWarp, "warpAmt", "Spherical Warp", 0.0, -1.0, 1.0, -1.0, 1.0);
    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, gWarp, "warpMode", "Warp Curve", DW_WARP_LENS);
        p->appendOption("Power (never folds)");
        p->appendOption("Lens (polynomial)");
    }
    mkAngle(desc, page, gWarp, "tiltX", "Tilt X", 0.0, 180.0, 0.1);
    mkAngle(desc, page, gWarp, "panY",  "Pan Y",  0.0, 180.0, 0.1);
    mkAngle(desc, page, gWarp, "rollZ", "Roll Z", 0.0, 180.0, 0.1);
    // Internal names stay offX/offY/offZ so existing projects keep their values.
    mkUnbounded(desc, page, gWarp, "offX", "Camera Translate X", 0.0, 2.0, 0.001);
    mkUnbounded(desc, page, gWarp, "offY", "Camera Translate Y", 0.0, 2.0, 0.001);
    mkUnbounded(desc, page, gWarp, "offZ", "Camera Translate Z", 0.0, 2.0, 0.001);

    // ================= OUTPUT =================================================
    OFX::GroupParamDescriptor *gOut = desc.defineGroupParam("grpOut");
    gOut->setLabels("Output", "Output", "Output");
    gOut->setOpen(true);
    page->addChild(*gOut);

    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, gOut, "outProj", "Output Projection", DW_PROJ_FISH);
        addProjectionOptions(p);
    }
    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, gOut, "outFishMap", "Output Fisheye Mapping", DW_FM_EQUIDIST);
        addFishMapOptions(p);
    }
    mkDouble(desc, page, gOut, "outFov",  "Output Dome FOV", 180.0, 1.0, 360.0, 1.0, 360.0);
    mkDouble(desc, page, gOut, "outZoom", "Output FOV / Zoom", 1.0, 0.05, 20.0, 0.25, 4.0);
    mkAngle(desc, page, gOut, "outRot", "Output Rotate", 0.0, 180.0, 0.1);
    mkDouble(desc, page, gOut, "rotOffX", "Rotate Offset X", 0.0, -10.0, 10.0, -1.0, 1.0);
    mkDouble(desc, page, gOut, "rotOffY", "Rotate Offset Y", 0.0, -10.0, 10.0, -1.0, 1.0);
    mkBool(desc, page, gOut, "flipH", "Flip Horizontal", false);
    mkBool(desc, page, gOut, "flipV", "Flip Vertical",   false);

    // ================= FRAME & UTILITY (separator) ============================
    OFX::GroupParamDescriptor *gUtil = desc.defineGroupParam("grpUtil");
    gUtil->setLabels("Frame & Utility", "Frame & Utility", "Frame & Utility");
    gUtil->setOpen(true);
    page->addChild(*gUtil);

    mkDouble(desc, page, gUtil, "par", "Pixel Aspect Ratio", 1.0, 0.25, 4.0, 0.5, 2.0);
    mkBool(desc, page, gUtil, "maskOn", "Mask On", false);
    mkDouble(desc, page, gUtil, "maskSoft", "Mask Softness", 0.005, 0.0, 0.5, 0.0, 0.25);
    mkBool(desc, page, gUtil, "guidesOn", "Show Guides", false);
    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, gUtil, "guideMode", "Guide Mode", DW_GUIDE_SRC);
        p->appendOption("Transformed Grid");
        p->appendOption("Dome Reference");
        p->appendOption("Both");
    }
    mkDouble(desc, page, gUtil, "guideStep",  "Guide Spacing",    15.0, 1.0, 90.0, 5.0, 45.0);
    // Width is now a screen-space quantity: percent of frame height. Hard range
    // and slider range are deliberately identical so the value box and the
    // slider cannot disagree.
    mkDouble(desc, page, gUtil, "guideWidth", "Guide Line Width", 0.1, 0.1, 1.0, 0.1, 1.0);
    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, gUtil, "quality", "Sampling Quality", 0);
        p->appendOption("Bilinear");
        p->appendOption("Bicubic");
        p->appendOption("2x2 Supersample, Bilinear");
        p->appendOption("2x2 Supersample, Bicubic");
        p->appendOption("4x4 Supersample, Bilinear");
        p->appendOption("4x4 Supersample, Bicubic");
    }
    {
        OFX::ChoiceParamDescriptor *p =
            mkChoice(desc, page, gUtil, "oobMode", "Outside Fill", 0);
        p->appendOption("Transparent");
        p->appendOption("Opaque Black");
    }
}

OFX::ImageEffect *DomeWarpFactory::createInstance(OfxImageEffectHandle handle, OFX::ContextEnum)
{
    return new DomeWarpPlugin(handle);
}

namespace OFX
{
    namespace Plugin
    {
        void getPluginIDs(OFX::PluginFactoryArray &ids)
        {
            static DomeWarpFactory p;
            ids.push_back(&p);
        }
    }
}
