// ============================================================================
//  DomeWarpCore.h  --  portable dome reprojection math
//
//  Single source of truth for the geometry. Compiles unchanged as:
//    - plain C++ (CPU render path, unit tests)
//    - CUDA          (nvcc defines __CUDACC__)
//    - Metal         (defines __METAL_VERSION__)
//    - OpenCL        (define DW_OPENCL on the build line)
//
//  CANONICAL SPACE
//    Unit direction vectors.  +Z = dome zenith (frame centre)
//                             +X = screen right
//                             +Y = screen up
//    Equirect (fulldome convention): north pole -> +Z, longitude 0 -> -Y,
//    i.e. FRONT OF DOME AT BOTTOM OF FRAME.
//
//  FORWARD PIPELINE (this file implements its inverse, per output pixel)
//    input pixels -> input scale/translate -> unproject -> spherical warp
//    -> rotate (roll Z, tilt X, pan Y) -> viewpoint offset -> output zoom
//    -> project -> fit -> mask -> guides
//
//
//
// Copyright (C) 2026 Kael Alden LLC
//
// This file is part of DomeWarp. DomeWarp is free software: you can
// redistribute it and/or modify it under the terms of the GNU General Public
// License as published by the Free Software Foundation, either version 3 of
// the License, or (at your option) any later version. See the LICENSE file
// in the repository root, or <https://www.gnu.org/licenses/>.
// ============================================================================
#ifndef DOMEWARP_CORE_H
#define DOMEWARP_CORE_H

#if defined(__CUDACC__)
  #define DW_FN __host__ __device__ inline
  #include <math.h>
#elif defined(__METAL_VERSION__)
  #define DW_FN inline
#elif defined(DW_OPENCL)
  #define DW_FN static inline
#else
  #define DW_FN inline
  #include <math.h>
#endif


// ---------------------------------------------------------- math portability --
// Metal Shading Language and OpenCL C spell these without the 'f' suffix.
#if defined(__METAL_VERSION__) || defined(DW_OPENCL)
  #define DW_SIN(x)     sin(x)
  #define DW_COS(x)     cos(x)
  #define DW_TAN(x)     tan(x)
  #define DW_ASIN(x)    asin(x)
  #define DW_ACOS(x)    acos(x)
  #define DW_ATAN(x)    atan(x)
  #define DW_ATAN2(y,x) atan2(y,x)
  #define DW_SQRT(x)    sqrt(x)
  #define DW_ABS(x)     fabs(x)
  #define DW_FLOOR(x)   floor(x)
  #define DW_POW(x,y)   pow(x,y)
  #define DW_MAX(a,b)   fmax(a,b)
  #define DW_MIN(a,b)   fmin(a,b)
#else
  #define DW_SIN(x)     sinf(x)
  #define DW_COS(x)     cosf(x)
  #define DW_TAN(x)     tanf(x)
  #define DW_ASIN(x)    asinf(x)
  #define DW_ACOS(x)    acosf(x)
  #define DW_ATAN(x)    atanf(x)
  #define DW_ATAN2(y,x) atan2f(y,x)
  #define DW_SQRT(x)    sqrtf(x)
  #define DW_ABS(x)     fabsf(x)
  #define DW_FLOOR(x)   floorf(x)
  #define DW_POW(x,y)   powf(x,y)
  #define DW_MAX(a,b)   fmaxf(a,b)
  #define DW_MIN(a,b)   fminf(a,b)
#endif

// Metal requires an address space qualifier on every pointer parameter.
#if defined(__METAL_VERSION__)
  #define DW_PTR thread
#else
  #define DW_PTR
#endif

#define DW_PI      3.14159265358979f
#define DW_HALFPI  1.57079632679490f
#define DW_D2R     0.01745329251994f

// ------------------------------------------------------------------ enums ---
enum DwProj { DW_PROJ_2D = 0, DW_PROJ_FISH = 1, DW_PROJ_SPHERE = 2,
              DW_PROJ_EQUI = 3, DW_PROJ_EQUIFIT = 4 };

enum DwFishMap { DW_FM_EQUIDIST = 0, DW_FM_EQUISOLID = 1,
                 DW_FM_STEREO = 2, DW_FM_ORTHO = 3 };

enum DwFit { DW_FIT_FIT = 0, DW_FIT_FILL = 1, DW_FIT_STRETCH = 2, DW_FIT_NONE = 3 };

enum DwCircleFit { DW_CF_HEIGHT = 0, DW_CF_WIDTH = 1, DW_CF_DIAG = 2 };

enum DwOrient { DW_ORIENT_DOME = 0, DW_ORIENT_AE = 1 };

// Stereo packing of an equirect input. Left eye is the top / left half.
enum DwStereo { DW_STEREO_MONO = 0, DW_STEREO_OU = 1, DW_STEREO_SBS = 2 };

enum DwWarpMode { DW_WARP_POWER = 0, DW_WARP_LENS = 1 };

enum DwGuideMode { DW_GUIDE_SRC = 0, DW_GUIDE_DOME = 1, DW_GUIDE_BOTH = 2 };

// ----------------------------------------------------------------- types ---
struct DwVec3 { float x, y, z; };

struct DwParams
{
    // input
    int   inProj;
    int   inFishMap;
    float inFovDeg;
    int   inCircleFit;
    float inScale;
    float inTransX;
    float inTransY;
    int   equiOrient;
    int   inStereo;       // DwStereo: how the equirect input is packed
    int   inEye;          // 0 = left (top / left half), 1 = right

    // warp
    float warpAmt;
    int   warpMode;

    // dome space
    float tiltXDeg;
    float panYDeg;
    float rollZDeg;
    float offX, offY, offZ;

    // output
    int   outProj;
    int   outFishMap;
    float outFovDeg;
    float outZoom;
    float outRotDeg;      // 2D rotation of the finished frame
    float rotOffX;        // pivot for that rotation, normalised output units
    float rotOffY;
    int   fitMode;
    int   flipH, flipV;
    float par;

    // utility
    int   maskOn;
    float maskSoft;
    int   guidesOn;
    int   guideMode;
    float guideStepDeg;
    float guideWidth;
};


// Geometry shared between the host dispatch code and the GPU kernel.
// Both sides include this header, so the layout cannot drift.
struct DwGPUDims
{
    int dstW, dstH;      // destination bounds size
    int srcW, srcH;      // source bounds size
    int dstStride;       // row stride in float4 units
    int srcStride;
    int winX, winY;      // render window origin, relative to dst bounds
    int winW, winH;
    int quality;         // 0 bilinear, 1 = 2x2, 2 = 4x4
    int oobOpaque;
    int srcPre;          // source arrives premultiplied
    int _pad;            // keep the struct 16-byte aligned for Metal
};

// Result of mapping one output pixel back to the source.
struct DwMap
{
    float srcX, srcY;   // source pixel coordinates (continuous)
    int   valid;        // 0 = nothing to sample, fill with outside colour
    int   wrapX;        // horizontal wrap (equirect) rather than clamp
    float guideSrc;     // 0..1 source-grid line coverage
    float guideDome;    // 0..1 dome-reference-grid line coverage
    float mask;         // 0..1 output mask multiplier
};

// ----------------------------------------------------------- small helpers ---
DW_FN float dwClamp(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

DW_FN float dwSmooth(float e0, float e1, float x)
{
    if (e1 <= e0) return x < e0 ? 0.0f : 1.0f;
    float t = dwClamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

DW_FN DwVec3 dwMakeVec3(float x, float y, float z)
{
    DwVec3 v; v.x = x; v.y = y; v.z = z; return v;
}

// ------------------------------------------------------- fisheye mappings ---
// hFov is the HALF field of view in radians. r is normalised: r = 1 at hFov.

DW_FN float dwFishRadius(float theta, float hFov, int mode)
{
    if (mode == DW_FM_EQUIDIST)  return theta / DW_MAX(hFov, 1e-4f);
    if (mode == DW_FM_EQUISOLID) return DW_SIN(theta * 0.5f) / DW_MAX(DW_SIN(hFov * 0.5f), 1e-4f);
    if (mode == DW_FM_STEREO)    return DW_TAN(theta * 0.5f) / DW_MAX(DW_TAN(dwClamp(hFov * 0.5f, 1e-4f, 1.5533f)), 1e-4f);
    float ho = DW_MIN(hFov, DW_HALFPI);
    return DW_SIN(theta) / DW_MAX(DW_SIN(ho), 1e-4f);
}

DW_FN float dwFishTheta(float r, float hFov, int mode)
{
    if (mode == DW_FM_EQUIDIST)  return r * hFov;
    if (mode == DW_FM_EQUISOLID) return 2.0f * DW_ASIN(dwClamp(r * DW_SIN(hFov * 0.5f), -1.0f, 1.0f));
    if (mode == DW_FM_STEREO)    return 2.0f * DW_ATAN(r * DW_TAN(dwClamp(hFov * 0.5f, 1e-4f, 1.5533f)));
    float ho = DW_MIN(hFov, DW_HALFPI);
    return DW_ASIN(dwClamp(r * DW_SIN(ho), -1.0f, 1.0f));
}

// --------------------------------------------------------------- unproject ---
// Normalised projection coords -> unit direction. Returns valid in *ok.
DW_FN DwVec3 dwUnproject(float x, float y, int proj, float hFov, int fmap,
                         int orient, int DW_PTR *ok)
{
    *ok = 1;

    if (proj == DW_PROJ_FISH || proj == DW_PROJ_SPHERE)
    {
        float r = DW_SQRT(x * x + y * y);
        if (r > 1.0f) { *ok = 0; return dwMakeVec3(0.0f, 0.0f, 1.0f); }
        float theta = (proj == DW_PROJ_SPHERE)
                        ? 2.0f * DW_ASIN(dwClamp(r, 0.0f, 1.0f))
                        : dwFishTheta(r, hFov, fmap);
        float phi = DW_ATAN2(y, x);
        float st  = DW_SIN(theta);
        return dwMakeVec3(st * DW_COS(phi), st * DW_SIN(phi), DW_COS(theta));
    }

    if (proj == DW_PROJ_EQUI || proj == DW_PROJ_EQUIFIT)
    {
        if (DW_ABS(x) > 1.0f || DW_ABS(y) > 1.0f) { *ok = 0; return dwMakeVec3(0.0f, 0.0f, 1.0f); }
        float lam = x * DW_PI;
        float lat = y * DW_HALFPI;
        float c   = DW_COS(lat);
        float dx  =  c * DW_SIN(lam);
        float dy  = -c * DW_COS(lam);
        float dz  =  DW_SIN(lat);
        if (orient == DW_ORIENT_AE) { float ty = dy; dy = dz; dz = -ty; }
        return dwMakeVec3(dx, dy, dz);
    }

    // 2D rectilinear pinhole looking along +Z
    float t  = DW_TAN(dwClamp(hFov, 5e-4f, 1.5533f));
    float dx = x * t;
    float dy = y * t;
    float n  = DW_SQRT(dx * dx + dy * dy + 1.0f);
    return dwMakeVec3(dx / n, dy / n, 1.0f / n);
}

// ----------------------------------------------------------------- project ---
// Unit direction -> normalised projection coords. Returns valid in *ok.
DW_FN void dwProject(DwVec3 d, int proj, float hFov, int fmap, int orient,
                     float DW_PTR *outX, float DW_PTR *outY, int DW_PTR *ok)
{
    *ok = 1; *outX = 0.0f; *outY = 0.0f;

    if (proj == DW_PROJ_FISH || proj == DW_PROJ_SPHERE)
    {
        float theta = DW_ACOS(dwClamp(d.z, -1.0f, 1.0f));
        float phi   = DW_ATAN2(d.y, d.x);
        float r;
        if (proj == DW_PROJ_SPHERE)
        {
            r = DW_SIN(theta * 0.5f);
        }
        else
        {
            if (theta > hFov) { *ok = 0; return; }
            r = dwFishRadius(theta, hFov, fmap);
        }
        if (r > 1.0f) { *ok = 0; return; }
        *outX = r * DW_COS(phi);
        *outY = r * DW_SIN(phi);
        return;
    }

    if (proj == DW_PROJ_EQUI || proj == DW_PROJ_EQUIFIT)
    {
        float ax = d.x, ay = d.y, az = d.z;
        if (orient == DW_ORIENT_AE) { float tz = az; az = ay; ay = -tz; }
        float lat = DW_ASIN(dwClamp(az, -1.0f, 1.0f));
        float lam = DW_ATAN2(ax, -ay);
        *outX = lam / DW_PI;
        *outY = lat / DW_HALFPI;
        return;
    }

    // 2D
    if (d.z <= 1e-4f) { *ok = 0; return; }
    float t = DW_TAN(dwClamp(hFov, 5e-4f, 1.5533f));
    *outX = (d.x / d.z) / t;
    *outY = (d.y / d.z) / t;
}

// ------------------------------------------------------- grid line coverage ---
DW_FN float dwGrid(float v, float step, float halfWidth)
{
    if (step <= 0.0f) return 0.0f;
    float m = v / step;
    float f = m - DW_FLOOR(m);
    float dist = (0.5f - DW_ABS(f - 0.5f)) * step;
    return 1.0f - dwSmooth(halfWidth * 0.5f, halfWidth, dist);
}

// ------------------------------------------------------------ angle helpers ---
// Wrap a degree difference into [-180, 180).
DW_FN float dwWrapDeg(float d)
{
    return d - 360.0f * DW_FLOOR((d + 180.0f) / 360.0f);
}

// Grid line coverage, anti-aliased in screen space.
//   v          value being gridded, in degrees
//   step       grid spacing, in degrees
//   gradPerPx  local |d(v)/d(pixel)|, degrees per pixel
//   halfPx     half line width, in pixels
// Dividing by the gradient converts an angular distance into a pixel distance,
// so lines keep constant thickness wherever the projection stretches.
DW_FN float dwGridAA(float v, float step, float gradPerPx, float halfPx)
{
    if (step <= 0.0f) return 0.0f;
    float m = v / step;
    float f = m - DW_FLOOR(m);
    float distDeg = (0.5f - DW_ABS(f - 0.5f)) * step;
    float distPx  = distDeg / DW_MAX(gradPerPx, 1e-6f);
    return 1.0f - dwSmooth(halfPx - 0.5f, halfPx + 0.5f, distPx);
}

DW_FN float dwLineAA(float distDeg, float gradPerPx, float halfPx)
{
    float distPx = DW_ABS(distDeg) / DW_MAX(gradPerPx, 1e-6f);
    return 1.0f - dwSmooth(halfPx - 0.5f, halfPx + 0.5f, distPx);
}

// Solid disc at the nadir, anti-aliased in screen space like the grid lines.
DW_FN float dwNadirCap(float thDeg, float stepDeg, float gradPerPx)
{
    float capDeg = DW_MAX(stepDeg * 0.25f, 1.0f);
    float distPx = ((180.0f - thDeg) - capDeg) / DW_MAX(gradPerPx, 1e-6f);
    return 1.0f - dwSmooth(-0.5f, 0.5f, distPx);
}

// ============================================ OUTPUT PIXEL -> DOME DIRECTION ==
// Everything from an output pixel through to a direction in transformed dome
// space. Split out so the guide code can evaluate it at neighbouring pixels and
// estimate screen-space derivatives.
struct DwStage
{
    DwVec3 view;    // direction before any rotation (fixed dome reference frame)
    DwVec3 dome;    // direction after rotation, viewpoint offset and warp
    float  maskR;   // pre-zoom normalised radius, drives the mask
    int    ok;
};

DW_FN DwStage dwOutputStage(const DwParams p, float fx, float fy, int W, int H)
{
    DwStage st;
    st.ok = 1;
    st.maskR = 0.0f;
    st.view = dwMakeVec3(0.0f, 0.0f, 1.0f);
    st.dome = dwMakeVec3(0.0f, 0.0f, 1.0f);

    float par = DW_MAX(p.par, 1e-4f);
    float Wsq = (float)W * par;
    float Hf  = (float)H;
    float cx  = ((float)W - 1.0f) * 0.5f;
    float cy  = (Hf - 1.0f) * 0.5f;

    if (p.flipH) fx = 2.0f * cx - fx;
    if (p.flipV) fy = 2.0f * cy - fy;

    float sx =  (fx - cx) * par;
    float sy = -(fy - cy);

    int   outCirc = (p.outProj == DW_PROJ_FISH || p.outProj == DW_PROJ_SPHERE);
    float ox, oy;

    if (outCirc)
    {
        if (p.fitMode == DW_FIT_STRETCH)
        {
            ox = sx / (0.5f * Wsq);
            oy = sy / (0.5f * Hf);
        }
        else
        {
            float halfExtent;
            if      (p.fitMode == DW_FIT_FILL) halfExtent = 0.5f * DW_MAX(Wsq, Hf);
            else if (p.fitMode == DW_FIT_NONE) halfExtent = 0.5f * Hf;
            else                               halfExtent = 0.5f * DW_MIN(Wsq, Hf);
            ox = sx / halfExtent;
            oy = sy / halfExtent;
        }
    }
    else if (p.outProj == DW_PROJ_EQUIFIT)
    {
        float cw, ch;
        if (Wsq / Hf >= 2.0f) { ch = Hf;  cw = 2.0f * Hf; }
        else                  { cw = Wsq; ch = 0.5f * Wsq; }
        ox = sx / (0.5f * cw);
        oy = sy / (0.5f * ch);
    }
    else if (p.outProj == DW_PROJ_EQUI)
    {
        ox = sx / (0.5f * Wsq);
        oy = sy / (0.5f * Hf);
    }
    else
    {
        ox = sx / (0.5f * Wsq);
        oy = sy / (0.5f * Wsq);
    }

    // Mask is measured on the raw frame, so it stays put under rotate and zoom.
    st.maskR = DW_SQRT(ox * ox + oy * oy);

    // Forward order is zoom then rotate, so undo rotation first.
    if (p.outRotDeg != 0.0f)
    {
        float ra = p.outRotDeg * DW_D2R;   // positive spins clockwise
        float rc = DW_COS(ra), rs = DW_SIN(ra);
        float dx = ox - p.rotOffX;
        float dy = oy - p.rotOffY;
        ox = dx * rc - dy * rs + p.rotOffX;
        oy = dx * rs + dy * rc + p.rotOffY;
    }

    float z = DW_MAX(p.outZoom, 1e-4f);
    ox /= z;
    oy /= z;

    float outHFov = p.outFovDeg * DW_D2R * 0.5f;
    int   ok = 1;
    DwVec3 v = dwUnproject(ox, oy, p.outProj, outHFov, p.outFishMap, p.equiOrient, &ok);
    if (!ok) st.ok = 0;
    st.view = v;

    // ---- inverse rotation: Rz(-roll) * Rx(tilt) * Ry(-pan) --------------------
    // Tilt X is deliberately the opposite sign to the other two: positive Tilt X
    // lifts the plate up and towards the back of the dome.
    {
        float ca, sa, tx, ty, tz;

        ca = DW_COS(-p.panYDeg * DW_D2R);  sa = DW_SIN(-p.panYDeg * DW_D2R);
        tx = v.x * ca + v.z * sa;  tz = -v.x * sa + v.z * ca;  v.x = tx; v.z = tz;

        ca = DW_COS(p.tiltXDeg * DW_D2R);  sa = DW_SIN(p.tiltXDeg * DW_D2R);
        ty = v.y * ca - v.z * sa;  tz =  v.y * sa + v.z * ca;  v.y = ty; v.z = tz;

        // Positive Roll Z spins the image clockwise.
        ca = DW_COS(p.rollZDeg * DW_D2R); sa = DW_SIN(p.rollZDeg * DW_D2R);
        tx = v.x * ca - v.y * sa;  ty =  v.x * sa + v.y * ca;  v.x = tx; v.y = ty;
    }

    // ---- viewpoint offset: trace from the offset point to the unit sphere -----
    // Trace from the camera position to the unit sphere. The camera is no
    // longer confined inside it: from outside, the dome reads as a ball in the
    // frame, which is what makes distant plates and 3D placement possible.
    if (p.offX != 0.0f || p.offY != 0.0f || p.offZ != 0.0f)
    {
        float qx = p.offX, qy = p.offY, qz = p.offZ;

        float bq = qx * v.x + qy * v.y + qz * v.z;
        float cq = qx * qx + qy * qy + qz * qz - 1.0f;   // < 0 while inside
        float disc = bq * bq - cq;
        if (disc < 0.0f)
        {
            st.ok = 0;                       // ray misses the sphere entirely
        }
        else
        {
            // Far intersection. The dome is a screen we look at from the
            // inside, so from outside we are looking into the bowl, not at the
            // back of a ball. Inside the sphere this is the only positive root,
            // so behaviour there is unchanged.
            float t = -bq + DW_SQRT(disc);
            if (t <= 1e-6f)
            {
                st.ok = 0;                   // sphere is entirely behind us
            }
            else
            {
                float hx = qx + t * v.x, hy = qy + t * v.y, hz = qz + t * v.z;
                float n = DW_SQRT(hx * hx + hy * hy + hz * hz);
                if (n > 1e-4f) { v.x = hx / n; v.y = hy / n; v.z = hz / n; }
            }
        }
    }

    // ---- inverse spherical warp: radial remap of theta ------------------------
    if (p.warpAmt != 0.0f && st.ok)
    {
        float thRef = DW_MAX(outHFov, 0.05f);
        float th    = DW_ACOS(dwClamp(v.z, -1.0f, 1.0f));
        float n     = th / thRef;
        float nn;
        if (p.warpMode == DW_WARP_POWER)
        {
            nn = DW_POW(DW_MAX(n, 0.0f), DW_POW(2.0f, -p.warpAmt));
        }
        else
        {
            // r' = r(1 + a r^2)/(1 + a), normalised so the rim stays put.
            // Monotonic only while a > -1/3; beyond that the curve folds, so
            // the pincushion direction is deliberately limited. Use Power mode
            // for stronger pincushion.
            float a = (p.warpAmt < 0.0f) ? (-p.warpAmt * 3.0f)
                                         : (-p.warpAmt * 0.32f);
            a = dwClamp(a, -0.32f, 3.0f);
            nn = n * (1.0f + a * n * n) / (1.0f + a);
        }
        float th2 = dwClamp(nn * thRef, 0.0f, DW_PI);
        float hor = DW_SQRT(DW_MAX(v.x * v.x + v.y * v.y, 0.0f));
        float s2  = DW_SIN(th2);
        if (hor > 1e-6f) { v.x = v.x / hor * s2; v.y = v.y / hor * s2; }
        else             { v.x = 0.0f; v.y = 0.0f; }
        v.z = DW_COS(th2);
    }

    st.dome = v;
    return st;
}

// -------------------------------------------------------- input eye rectangle ---
// The part of the source frame the input projection lives in, in top-down
// pixels. The whole frame, except for an equirect input packed as an
// over/under or side-by-side stereo pair, where it is the chosen eye. The
// samplers wrap and clamp inside this rectangle so the two eyes never bleed
// into each other at the seam.
DW_FN void dwInputRect(const DwParams p, int W, int H,
                       int DW_PTR *x0, int DW_PTR *y0, int DW_PTR *w, int DW_PTR *h)
{
    *x0 = 0; *y0 = 0; *w = W; *h = H;
    if (p.inProj != DW_PROJ_EQUI && p.inProj != DW_PROJ_EQUIFIT) return;
    if (p.inStereo == DW_STEREO_OU)
    {
        *h  = H / 2;
        *y0 = (p.inEye != 0) ? *h : 0;
    }
    else if (p.inStereo == DW_STEREO_SBS)
    {
        *w  = W / 2;
        *x0 = (p.inEye != 0) ? *w : 0;
    }
}

// ======================================================== MAP ONE PIXEL ======
DW_FN DwMap dwMapPixel(const DwParams p, float fx, float fy, int W, int H)
{
    DwMap m;
    m.srcX = 0.0f; m.srcY = 0.0f; m.valid = 1; m.wrapX = 0;
    m.guideSrc = 0.0f; m.guideDome = 0.0f; m.mask = 1.0f;

    float par = DW_MAX(p.par, 1e-4f);
    float Wsq = (float)W * par;
    float Hf  = (float)H;
    float cx  = ((float)W - 1.0f) * 0.5f;
    float cy  = (Hf - 1.0f) * 0.5f;

    DwStage st = dwOutputStage(p, fx, fy, W, H);
    if (!st.ok) m.valid = 0;

    DwVec3 v = st.dome;

    // ---- guides ---------------------------------------------------------------
    // Evaluated at two neighbouring pixels to estimate screen-space derivatives,
    // so line width is in pixels rather than degrees. Costs three evaluations of
    // the chain, which is why it is skipped entirely when guides are off.
    if (p.guidesOn && st.ok)
    {
        DwStage sx1 = dwOutputStage(p, fx + 1.0f, fy, W, H);
        DwStage sy1 = dwOutputStage(p, fx, fy + 1.0f, W, H);

        // line half width as a fraction of frame height, floored so it never
        // disappears entirely on small proxies
        // Guide Line Width is a percentage of frame height; this is the half
        // width in pixels, floored so lines never vanish on small proxies.
        float halfPx = DW_MAX(p.guideWidth * 0.005f * Hf, 0.5f);

        if (p.guideMode == DW_GUIDE_SRC || p.guideMode == DW_GUIDE_BOTH)
        {
            float th  = DW_ACOS(dwClamp(v.z, -1.0f, 1.0f)) / DW_D2R;
            float ph  = DW_ATAN2(v.y, v.x) / DW_D2R;
            float thX = DW_ACOS(dwClamp(sx1.dome.z, -1.0f, 1.0f)) / DW_D2R;
            float thY = DW_ACOS(dwClamp(sy1.dome.z, -1.0f, 1.0f)) / DW_D2R;
            float phX = DW_ATAN2(sx1.dome.y, sx1.dome.x) / DW_D2R;
            float phY = DW_ATAN2(sy1.dome.y, sy1.dome.x) / DW_D2R;

            float dTx = thX - th,            dTy = thY - th;
            float dPx = dwWrapDeg(phX - ph), dPy = dwWrapDeg(phY - ph);
            float gT = DW_SQRT(dTx * dTx + dTy * dTy);
            float gP = DW_SQRT(dPx * dPx + dPy * dPy);

            float ring = dwGridAA(th, p.guideStepDeg, gT, halfPx);
            float mer  = dwGridAA(ph, 30.0f, gP, halfPx);
            float hor  = dwLineAA(th - 90.0f, gT, halfPx * 1.6f);
            // Solid cap at the nadir. The zenith already reads as a dot where
            // the meridians converge; this makes the two ends distinguishable.
            float cap  = dwNadirCap(th, p.guideStepDeg, gT);
            m.guideSrc = DW_MAX(DW_MAX(DW_MAX(ring, mer), hor), cap);
        }

        if (p.guideMode == DW_GUIDE_DOME || p.guideMode == DW_GUIDE_BOTH)
        {
            float th  = DW_ACOS(dwClamp(st.view.z, -1.0f, 1.0f)) / DW_D2R;
            float ph  = DW_ATAN2(st.view.y, st.view.x) / DW_D2R;
            float thX = DW_ACOS(dwClamp(sx1.view.z, -1.0f, 1.0f)) / DW_D2R;
            float thY = DW_ACOS(dwClamp(sy1.view.z, -1.0f, 1.0f)) / DW_D2R;
            float phX = DW_ATAN2(sx1.view.y, sx1.view.x) / DW_D2R;
            float phY = DW_ATAN2(sy1.view.y, sy1.view.x) / DW_D2R;

            float dTx = thX - th,            dTy = thY - th;
            float dPx = dwWrapDeg(phX - ph), dPy = dwWrapDeg(phY - ph);
            float gT = DW_SQRT(dTx * dTx + dTy * dTy);
            float gP = DW_SQRT(dPx * dPx + dPy * dPy);

            float ring = dwGridAA(th, p.guideStepDeg, gT, halfPx);
            float mer  = dwGridAA(ph, 30.0f, gP, halfPx);
            float hor  = dwLineAA(th - 90.0f, gT, halfPx * 1.6f);
            float cap  = dwNadirCap(th, p.guideStepDeg, gT);
            // The reference grid sits behind the transformed one at half weight.
            m.guideDome = DW_MAX(DW_MAX(DW_MAX(ring, mer), hor), cap) * 0.5f;
        }
    }

    // ---- project into the input ----------------------------------------------
    float inHFov = p.inFovDeg * DW_D2R * 0.5f;
    float px = 0.0f, py = 0.0f;
    int   ok2 = 1;
    dwProject(v, p.inProj, inHFov, p.inFishMap, p.equiOrient, &px, &py, &ok2);
    if (!ok2) m.valid = 0;

    // ---- inverse input scale / translate -------------------------------------
    float isc = DW_MAX(p.inScale, 1e-4f);
    float ux = (px - p.inTransX) / isc;
    float uy = (py - p.inTransY) / isc;

    // ---- normalised source coords -> source pixels ----------------------------
    // An equirect input may be one eye of a stereo pair packed into the frame,
    // in which case the equirect below fills that eye's rectangle, not the frame.
    int ex0, ey0, ew, eh;
    dwInputRect(p, W, H, &ex0, &ey0, &ew, &eh);
    float ecx = (float)ex0 + ((float)ew - 1.0f) * 0.5f;
    float ecy = (float)ey0 + ((float)eh - 1.0f) * 0.5f;

    int inCirc = (p.inProj == DW_PROJ_FISH || p.inProj == DW_PROJ_SPHERE);

    if (inCirc)
    {
        if (ux * ux + uy * uy > 1.0f) m.valid = 0;
        float halfExtent;
        if      (p.inCircleFit == DW_CF_WIDTH) halfExtent = 0.5f * Wsq;
        else if (p.inCircleFit == DW_CF_DIAG)  halfExtent = 0.5f * DW_SQRT(Wsq * Wsq + Hf * Hf);
        else                                   halfExtent = 0.5f * Hf;
        m.srcX = cx + (ux * halfExtent) / par;
        m.srcY = cy - (uy * halfExtent);
    }
    else if (p.inProj == DW_PROJ_EQUIFIT)
    {
        float eWsq = (float)ew * par;
        float eHf  = (float)eh;
        float cw, ch;
        if (eWsq / eHf >= 2.0f) { ch = eHf;  cw = 2.0f * eHf; }
        else                    { cw = eWsq; ch = 0.5f * eWsq; }
        if (DW_ABS(uy) > 1.0f) m.valid = 0;
        m.srcX = ecx + (ux * 0.5f * cw) / par;
        m.srcY = ecy - (uy * 0.5f * ch);
        m.wrapX = (cw >= eWsq - 0.5f) ? 1 : 0;
    }
    else if (p.inProj == DW_PROJ_EQUI)
    {
        float eWsq = (float)ew * par;
        if (DW_ABS(uy) > 1.0f) m.valid = 0;
        m.srcX = ecx + (ux * 0.5f * eWsq) / par;
        m.srcY = ecy - (uy * 0.5f * (float)eh);
        m.wrapX = 1;
    }
    else
    {
        m.srcX = cx + (ux * 0.5f * Wsq) / par;
        m.srcY = cy - (uy * 0.5f * Wsq);
    }

    if (!m.wrapX && (m.srcX < (float)ex0 - 0.5f || m.srcX > (float)(ex0 + ew) - 0.5f)) m.valid = 0;
    if (m.srcY < (float)ey0 - 0.5f || m.srcY > (float)(ey0 + eh) - 0.5f) m.valid = 0;

    // ---- mask -----------------------------------------------------------------
    if (p.maskOn)
        m.mask = 1.0f - dwSmooth(1.0f - DW_MAX(p.maskSoft, 1e-4f), 1.0f, st.maskR);

    return m;
}

// Sensible defaults: pure pass-through when in and out projections match.
DW_FN DwParams dwDefaultParams()
{
    DwParams p;
    p.inProj = DW_PROJ_FISH; p.inFishMap = DW_FM_EQUIDIST; p.inFovDeg = 180.0f;
    p.inCircleFit = DW_CF_HEIGHT; p.inScale = 1.0f; p.inTransX = 0.0f; p.inTransY = 0.0f;
    p.equiOrient = DW_ORIENT_DOME;
    p.inStereo = DW_STEREO_MONO; p.inEye = 0;
    p.warpAmt = 0.0f; p.warpMode = DW_WARP_LENS;
    p.tiltXDeg = 0.0f; p.panYDeg = 0.0f; p.rollZDeg = 0.0f;
    p.offX = 0.0f; p.offY = 0.0f; p.offZ = 0.0f;
    p.outProj = DW_PROJ_FISH; p.outFishMap = DW_FM_EQUIDIST; p.outFovDeg = 180.0f;
    p.outZoom = 1.0f; p.outRotDeg = 0.0f; p.rotOffX = 0.0f; p.rotOffY = 0.0f;
    p.fitMode = DW_FIT_FIT;   /* fixed: control removed */ p.flipH = 0; p.flipV = 0; p.par = 1.0f;
    p.maskOn = 0; p.maskSoft = 0.005f; p.guidesOn = 0; p.guideMode = DW_GUIDE_SRC;
    p.guideStepDeg = 15.0f; p.guideWidth = 0.1f;
    return p;
}

#endif // DOMEWARP_CORE_H
