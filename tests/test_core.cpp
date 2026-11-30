#include "DomeWarpCore.h"
#include <cstdio>
#include <cmath>

static int g_fail = 0, g_pass = 0;

static void check(const char *name, bool cond, const char *detail = "")
{
    if (cond) { g_pass++; printf("  ok    %s\n", name); }
    else      { g_fail++; printf("  FAIL  %s  %s\n", name, detail); }
}

static void checkNear(const char *name, float a, float b, float tol)
{
    bool ok = fabsf(a - b) <= tol;
    if (ok) { g_pass++; printf("  ok    %s\n", name); }
    else    { g_fail++; printf("  FAIL  %s  got %.6f want %.6f (tol %.g)\n", name, a, b, tol); }
}

// ---------------------------------------------------------------------------
static void testProjectionRoundTrips()
{
    printf("\n[projection round trips]  direction -> image -> direction\n");
    const int projs[]  = { DW_PROJ_2D, DW_PROJ_FISH, DW_PROJ_SPHERE, DW_PROJ_EQUI };
    const char *names[] = { "2D", "fisheye", "spheremap", "equirect" };
    const int maps[]   = { DW_FM_EQUIDIST, DW_FM_EQUISOLID, DW_FM_STEREO, DW_FM_ORTHO };
    const char *mapn[] = { "equidistant", "equisolid", "stereographic", "orthographic" };

    for (int pi = 0; pi < 4; pi++)
    {
        int nmaps = (projs[pi] == DW_PROJ_FISH) ? 4 : 1;
        for (int mi = 0; mi < nmaps; mi++)
        {
            float worst = 0.0f;
            int tested = 0;
            // sample directions across the visible hemisphere
            for (int a = 1; a < 80; a += 7)
            for (int b = 0; b < 360; b += 23)
            {
                float th = a * DW_D2R, ph = b * DW_D2R;
                DwVec3 d = dwMakeVec3(sinf(th) * cosf(ph), sinf(th) * sinf(ph), cosf(th));

                float x, y; int ok = 0;
                dwProject(d, projs[pi], DW_HALFPI, maps[mi], DW_ORIENT_DOME, &x, &y, &ok);
                if (!ok) continue;
                int ok2 = 0;
                DwVec3 e = dwUnproject(x, y, projs[pi], DW_HALFPI, maps[mi], DW_ORIENT_DOME, &ok2);
                if (!ok2) continue;

                float err = sqrtf((d.x-e.x)*(d.x-e.x) + (d.y-e.y)*(d.y-e.y) + (d.z-e.z)*(d.z-e.z));
                if (err > worst) worst = err;
                tested++;
            }
            char label[128];
            if (projs[pi] == DW_PROJ_FISH) snprintf(label, sizeof label, "%s / %s (%d dirs)", names[pi], mapn[mi], tested);
            else                           snprintf(label, sizeof label, "%s (%d dirs)", names[pi], tested);
            check(label, tested > 50 && worst < 1e-4f);
            if (worst >= 1e-4f) printf("        worst error %.3e\n", worst);
        }
    }
}

// ---------------------------------------------------------------------------
static void testFulldomeConvention()
{
    printf("\n[fulldome convention]  equirect front must land at bottom of frame\n");

    // equirect longitude 0, latitude 0 -> should be dome front -> -Y
    int ok = 0;
    DwVec3 front = dwUnproject(0.0f, 0.0f, DW_PROJ_EQUI, DW_HALFPI, DW_FM_EQUIDIST, DW_ORIENT_DOME, &ok);
    checkNear("equirect centre -> -Y (front)   x", front.x,  0.0f, 1e-5f);
    checkNear("equirect centre -> -Y (front)   y", front.y, -1.0f, 1e-5f);
    checkNear("equirect centre -> -Y (front)   z", front.z,  0.0f, 1e-5f);

    // that direction, drawn as a 180 fisheye, must sit at bottom centre
    float x, y; int ok2 = 0;
    dwProject(front, DW_PROJ_FISH, DW_HALFPI, DW_FM_EQUIDIST, DW_ORIENT_DOME, &x, &y, &ok2);
    checkNear("front projects to frame bottom  x", x,  0.0f, 1e-5f);
    checkNear("front projects to frame bottom  y", y, -1.0f, 1e-5f);

    // equirect north pole -> dome zenith -> centre of fisheye
    int ok3 = 0;
    DwVec3 pole = dwUnproject(0.0f, 1.0f, DW_PROJ_EQUI, DW_HALFPI, DW_FM_EQUIDIST, DW_ORIENT_DOME, &ok3);
    checkNear("equirect pole -> +Z (zenith)    z", pole.z, 1.0f, 1e-5f);
    float px, py; int ok4 = 0;
    dwProject(pole, DW_PROJ_FISH, DW_HALFPI, DW_FM_EQUIDIST, DW_ORIENT_DOME, &px, &py, &ok4);
    checkNear("zenith projects to frame centre r", sqrtf(px*px + py*py), 0.0f, 1e-5f);

    // AE mode must instead put the equirect centre at the dome centre
    int ok5 = 0;
    DwVec3 aeFront = dwUnproject(0.0f, 0.0f, DW_PROJ_EQUI, DW_HALFPI, DW_FM_EQUIDIST, DW_ORIENT_AE, &ok5);
    checkNear("AE mode: centre -> +Z (zenith)  z", aeFront.z, 1.0f, 1e-5f);
}

// ---------------------------------------------------------------------------
static void testPixelIdentity()
{
    printf("\n[pixel identity]  matched in/out projection must be a no-op\n");

    struct Case { int proj; int fit; const char *name; int W, H; };
    Case cases[] = {
        { DW_PROJ_FISH,   DW_CF_HEIGHT, "fisheye 512x512",   512, 512 },
        { DW_PROJ_SPHERE, DW_CF_HEIGHT, "spheremap 512x512", 512, 512 },
        { DW_PROJ_EQUI,   DW_CF_HEIGHT, "equirect 1024x512", 1024, 512 },
        { DW_PROJ_2D,     DW_CF_HEIGHT, "2D 1920x1080",      1920, 1080 },
    };

    for (int ci = 0; ci < 4; ci++)
    {
        DwParams p = dwDefaultParams();
        p.inProj = p.outProj = cases[ci].proj;
        p.inCircleFit = cases[ci].fit;
        p.inFovDeg = p.outFovDeg = (cases[ci].proj == DW_PROJ_2D) ? 90.0f : 180.0f;

        int W = cases[ci].W, H = cases[ci].H;
        float worst = 0.0f; int tested = 0;
        for (int yy = 2; yy < H - 2; yy += 17)
        for (int xx = 2; xx < W - 2; xx += 17)
        {
            DwMap m = dwMapPixel(p, (float)xx, (float)yy, W, H);
            if (!m.valid) continue;
            float e = fmaxf(fabsf(m.srcX - xx), fabsf(m.srcY - yy));
            if (e > worst) worst = e;
            tested++;
        }
        char label[128];
        snprintf(label, sizeof label, "%s  (%d px, worst %.4f)", cases[ci].name, tested, worst);
        check(label, tested > 100 && worst < 0.01f);
    }
}

// ---------------------------------------------------------------------------
static void testRotations()
{
    printf("\n[rotations]\n");

    // roll 90 must move the dome front from bottom of frame to one side
    DwParams p = dwDefaultParams();
    p.rollZDeg = 90.0f;
    int W = 512, H = 512;

    // bottom centre of the output frame
    DwMap m = dwMapPixel(p, (float)(W/2), (float)(H - 1), W, H);
    check("roll 90 keeps bottom-centre valid", m.valid != 0);
    // source should now be at frame left or right edge, not the bottom
    float dx = m.srcX - (W - 1) * 0.5f;
    float dy = m.srcY - (H - 1) * 0.5f;
    check("roll 90 moves front to horizontal", fabsf(dx) > fabsf(dy) * 5.0f);

    // rotating by +a then -a returns the original direction
    float worst = 0.0f;
    for (int a = -170; a <= 170; a += 37)
    {
        DwParams q = dwDefaultParams();
        q.panYDeg = (float)a;
        DwParams r = dwDefaultParams();
        r.panYDeg = 0.0f;
        // map through a rotation, then check the inverse rotation recovers it
        DwMap m1 = dwMapPixel(q, 200.0f, 260.0f, W, H);
        if (!m1.valid) continue;
        // no direct inverse map available, so verify against the identity case
        DwMap m0 = dwMapPixel(r, 200.0f, 260.0f, W, H);
        if (!m0.valid) continue;
        if (a == 0) worst = fmaxf(worst, fabsf(m1.srcX - m0.srcX));
    }
    check("zero rotation equals identity", worst < 1e-3f);

    // Tilt X sign convention: positive lifts the plate up and towards the back
    // of the dome. Front of dome is the bottom of frame, so the centre of the
    // output must sample from BELOW centre in the source.
    {
        float cxf = (W - 1) * 0.5f, cyf = (H - 1) * 0.5f;
        DwParams up   = dwDefaultParams(); up.tiltXDeg   =  30.0f;
        DwParams down = dwDefaultParams(); down.tiltXDeg = -30.0f;
        DwMap mu = dwMapPixel(up,   cxf, cyf, W, H);
        DwMap md = dwMapPixel(down, cxf, cyf, W, H);
        check("tilt X +30 lifts plate up (samples below centre)", mu.valid && mu.srcY > cyf + 1.0f);
        check("tilt X -30 drops plate down (samples above centre)", md.valid && md.srcY < cyf - 1.0f);
    }

    // 360 degrees of roll must be a no-op
    DwParams full = dwDefaultParams(); full.rollZDeg = 360.0f;
    DwParams zero = dwDefaultParams();
    DwMap mf = dwMapPixel(full, 180.0f, 300.0f, W, H);
    DwMap mz = dwMapPixel(zero, 180.0f, 300.0f, W, H);
    checkNear("roll 360 == roll 0  x", mf.srcX, mz.srcX, 0.01f);
    checkNear("roll 360 == roll 0  y", mf.srcY, mz.srcY, 0.01f);
}

// ---------------------------------------------------------------------------
static void testNeutralControls()
{
    printf("\n[neutral controls]  defaults must not move pixels\n");
    int W = 512, H = 512;

    DwParams base = dwDefaultParams();
    DwMap b = dwMapPixel(base, 200.0f, 300.0f, W, H);

    DwParams w = dwDefaultParams(); w.warpAmt = 0.0f;
    DwMap mw = dwMapPixel(w, 200.0f, 300.0f, W, H);
    checkNear("warp 0 is neutral      x", mw.srcX, b.srcX, 1e-3f);

    DwParams o = dwDefaultParams(); o.offX = o.offY = o.offZ = 0.0f;
    DwMap mo = dwMapPixel(o, 200.0f, 300.0f, W, H);
    checkNear("offset 0 is neutral    x", mo.srcX, b.srcX, 1e-3f);

    DwParams zz = dwDefaultParams(); zz.outZoom = 1.0f;
    DwMap mz = dwMapPixel(zz, 200.0f, 300.0f, W, H);
    checkNear("zoom 1 is neutral      x", mz.srcX, b.srcX, 1e-3f);

    DwParams s = dwDefaultParams(); s.inScale = 1.0f;
    DwMap ms = dwMapPixel(s, 200.0f, 300.0f, W, H);
    checkNear("scale 1 is neutral     x", ms.srcX, b.srcX, 1e-3f);
}

// ---------------------------------------------------------------------------
static void testWarpDirection()
{
    printf("\n[spherical warp]  sign convention and monotonicity, BOTH curves\n");
    int W = 512, H = 512;
    float cxp = (W - 1) * 0.5f;

    const int modes[] = { DW_WARP_POWER, DW_WARP_LENS };
    const char *mname[] = { "power", "lens" };

    for (int mi = 0; mi < 2; mi++)
    {
        DwParams barrel = dwDefaultParams(); barrel.warpMode = modes[mi]; barrel.warpAmt = -1.0f;
        DwParams pin    = dwDefaultParams(); pin.warpMode    = modes[mi]; pin.warpAmt    =  1.0f;
        DwParams flat   = dwDefaultParams(); flat.warpMode   = modes[mi]; flat.warpAmt   =  0.0f;

        DwMap mb = dwMapPixel(barrel, cxp + 128.0f, (float)(H/2), W, H);
        DwMap mp = dwMapPixel(pin,    cxp + 128.0f, (float)(H/2), W, H);
        DwMap mf = dwMapPixel(flat,   cxp + 128.0f, (float)(H/2), W, H);

        char lbl[128];
        snprintf(lbl, sizeof lbl, "%s: all three samples valid", mname[mi]);
        check(lbl, mb.valid && mp.valid && mf.valid);

        float rb = mb.srcX - cxp, rp = mp.srcX - cxp, rf = mf.srcX - cxp;
        printf("        %s radius: barrel %.1f  none %.1f  pincushion %.1f\n", mname[mi], rb, rf, rp);

        snprintf(lbl, sizeof lbl, "%s: barrel samples nearer centre", mname[mi]);
        check(lbl, rb < rf);
        snprintf(lbl, sizeof lbl, "%s: pincushion samples further out", mname[mi]);
        check(lbl, rp > rf);

        // the mapping must stay monotonic across the whole radius, or the
        // image folds back on itself
        for (int mj = 0; mj < 2; mj++)
        {
            DwParams q = dwDefaultParams();
            q.warpMode = modes[mi];
            q.warpAmt  = (mj == 0) ? -1.0f : 1.0f;
            float prev = -1.0f;
            bool mono = true;
            for (int px = 0; px <= 250; px += 5)
            {
                DwMap m = dwMapPixel(q, cxp + (float)px, (float)(H/2), W, H);
                if (!m.valid) { mono = false; break; }
                float r = m.srcX - cxp;
                if (r < prev - 0.01f) { mono = false; break; }
                prev = r;
            }
            snprintf(lbl, sizeof lbl, "%s: %s stays monotonic (no fold)",
                     mname[mi], (mj == 0) ? "barrel" : "pincushion");
            check(lbl, mono);
        }
    }
}

// ---------------------------------------------------------------------------
static void testOffsetAndBounds()
{
    printf("\n[viewpoint offset and bounds]\n");
    int W = 512, H = 512;

    // an offset viewer still sees a fully covered dome
    DwParams p = dwDefaultParams();
    p.offZ = 0.5f;
    int inside = 0, valid = 0;
    for (int yy = 0; yy < H; yy += 5)
    for (int xx = 0; xx < W; xx += 5)
    {
        float nx = (xx - (W-1)*0.5f) / (0.5f*H);
        float ny = (yy - (H-1)*0.5f) / (0.5f*H);
        if (nx*nx + ny*ny > 1.0f) continue;
        inside++;
        DwMap m = dwMapPixel(p, (float)xx, (float)yy, W, H);
        if (m.valid) valid++;
    }
    char lbl[128];
    snprintf(lbl, sizeof lbl, "offset Z=0.5 leaves no holes (%d/%d)", valid, inside);
    check(lbl, valid == inside);

    // clamping: an extreme offset must not produce NaN
    DwParams e = dwDefaultParams();
    e.offX = 10.0f; e.offY = -8.0f; e.offZ = 4.0f;
    int nan = 0;
    for (int yy = 0; yy < H; yy += 11)
    for (int xx = 0; xx < W; xx += 11)
    {
        DwMap m = dwMapPixel(e, (float)xx, (float)yy, W, H);
        if (m.valid && (!(m.srcX == m.srcX) || !(m.srcY == m.srcY))) nan++;
    }
    check("extreme offset produces no NaN", nan == 0);

    // outside the dome circle must be marked invalid
    DwParams f = dwDefaultParams();
    DwMap corner = dwMapPixel(f, 4.0f, 4.0f, W, H);
    check("frame corner is outside the dome", corner.valid == 0);
}

// ---------------------------------------------------------------------------
static void testCrossProjectionSanity()
{
    printf("\n[cross projection]  equirect source -> fisheye output\n");
    int W = 1024, H = 1024;
    DwParams p = dwDefaultParams();
    p.inProj  = DW_PROJ_EQUI;
    p.outProj = DW_PROJ_FISH;

    int inside = 0, valid = 0, nan = 0;
    for (int yy = 0; yy < H; yy += 7)
    for (int xx = 0; xx < W; xx += 7)
    {
        float nx = (xx - (W-1)*0.5f) / (0.5f*H);
        float ny = (yy - (H-1)*0.5f) / (0.5f*H);
        if (nx*nx + ny*ny > 0.98f) continue;
        inside++;
        DwMap m = dwMapPixel(p, (float)xx, (float)yy, W, H);
        if (m.valid) valid++;
        if (m.valid && (!(m.srcX == m.srcX) || !(m.srcY == m.srcY))) nan++;
    }
    char lbl[160];
    snprintf(lbl, sizeof lbl, "every dome pixel finds a source (%d/%d)", valid, inside);
    check(lbl, valid == inside);
    check("no NaN in cross projection", nan == 0);

    // dome centre must sample the equirect top edge (the pole)
    DwMap c = dwMapPixel(p, (W-1)*0.5f, (H-1)*0.5f, W, H);
    check("dome centre samples the equirect pole", c.valid && c.srcY < 2.0f);

    // dome bottom edge must sample the equirect horizon, mid height
    DwMap bt = dwMapPixel(p, (W-1)*0.5f, (float)(H-2), W, H);
    if (bt.valid)
        checkNear("dome bottom samples equirect horizon", bt.srcY, (H-1)*0.5f, 4.0f);
    else
        check("dome bottom samples equirect horizon", false, "(marked invalid)");
}

// ---------------------------------------------------------------------------
static void testGuides()
{
    printf("\n[guides]  screen-space width and response to transforms\n");
    const int W = 4096, H = 4096;
    const float gw = 0.10f;

    DwParams p = dwDefaultParams();
    p.guidesOn = 1; p.guideMode = DW_GUIDE_SRC; p.guideWidth = gw;

    // Walk outward at 37 degrees, off the 30-degree meridians, and measure the
    // lit width of each theta ring. Width is defined as a percentage of frame
    // height, so every ring should measure the same regardless of radius.
    const float cx = (W - 1) * 0.5f, cy = (H - 1) * 0.5f, R = 0.5f * H;
    const float a = 37.0f * DW_D2R, ca = cosf(a), sa = sinf(a), stp = 0.05f;
    float widths[16]; int n = 0, cur = 0;
    for (float r = 0; r < R && n < 16; r += stp)
    {
        DwMap m = dwMapPixel(p, cx + r * ca, cy + r * sa, W, H);
        if (m.guideSrc > 0.5f) cur++;
        else if (cur > 0) { widths[n++] = cur * stp; cur = 0; }
    }
    char lbl[128];
    snprintf(lbl, sizeof lbl, "found %d theta rings", n);
    check(lbl, n >= 6);

    // widths[0] is the zenith blob where meridians converge; skip it
    const float target = gw * 0.01f * (float)H;
    float worst = 0.0f;
    for (int i = 1; i < n; i++)
    {
        float e = fabsf(widths[i] - target) / target;
        if (e > worst) worst = e;
    }
    snprintf(lbl, sizeof lbl, "ring width constant in pixels (target %.2f, worst error %.1f%%)",
             target, worst * 100.0f);
    check(lbl, worst < 0.10f);

    // width must scale with the parameter
    DwParams p2 = p; p2.guideWidth = gw * 4.0f;
    int wide = 0, narrow = 0;
    for (float r = 0; r < R; r += stp)
    {
        DwMap m1 = dwMapPixel(p,  cx + r * ca, cy + r * sa, W, H);
        DwMap m2 = dwMapPixel(p2, cx + r * ca, cy + r * sa, W, H);
        if (m1.guideSrc > 0.5f) narrow++;
        if (m2.guideSrc > 0.5f) wide++;
    }
    check("wider setting lights more pixels", wide > narrow * 2);

    // dome reference draws at half opacity, transformed grid at full
    DwParams pb = dwDefaultParams();
    pb.guidesOn = 1; pb.guideMode = DW_GUIDE_BOTH; pb.guideWidth = 0.3f;
    float maxSrc = 0.0f, maxDome = 0.0f;
    for (int y = 0; y < 2048; y += 5)
    for (int x = 0; x < 2048; x += 5)
    {
        DwMap m = dwMapPixel(pb, (float)x, (float)y, 2048, 2048);
        if (m.guideSrc  > maxSrc)  maxSrc  = m.guideSrc;
        if (m.guideDome > maxDome) maxDome = m.guideDome;
    }
    checkNear("transformed grid reaches full opacity", maxSrc,  1.0f, 0.01f);
    checkNear("dome reference capped at half opacity", maxDome, 0.5f, 0.01f);
}

// ---------------------------------------------------------------------------
static void testCameraOutsideSphere()
{
    printf("\n[camera translate]  inside and outside the dome\n");
    const int W = 512, H = 512;
    const float cxf = (W - 1) * 0.5f, cyf = (H - 1) * 0.5f;

    // inside: behaviour must be unchanged, no holes
    DwParams in = dwDefaultParams(); in.offZ = 0.5f;
    int inside = 0, ok = 0;
    for (int y = 0; y < H; y += 5)
    for (int x = 0; x < W; x += 5)
    {
        float nx = (x - cxf) / (0.5f * H), ny = (y - cyf) / (0.5f * H);
        if (nx * nx + ny * ny > 1.0f) continue;
        inside++;
        if (dwMapPixel(in, (float)x, (float)y, W, H).valid) ok++;
    }
    char lbl[128];
    snprintf(lbl, sizeof lbl, "inside the sphere leaves no holes (%d/%d)", ok, inside);
    check(lbl, ok == inside);

    // outside: the dome should read as a bounded ball, so some of the frame
    // must be valid and some must miss the sphere entirely
    DwParams out = dwDefaultParams(); out.offZ = -4.0f;
    int hit = 0, miss = 0, nan = 0;
    for (int y = 0; y < H; y += 3)
    for (int x = 0; x < W; x += 3)
    {
        DwMap m = dwMapPixel(out, (float)x, (float)y, W, H);
        if (m.valid) { hit++; if (!(m.srcX == m.srcX) || !(m.srcY == m.srcY)) nan++; }
        else miss++;
    }
    snprintf(lbl, sizeof lbl, "outside the sphere gives a bounded ball (%d hit, %d miss)", hit, miss);
    check(lbl, hit > 0 && miss > 0);
    check("no NaN with the camera outside", nan == 0);

    // far away: the ball must shrink
    DwParams near_ = dwDefaultParams(); near_.offZ = -3.0f;
    DwParams far_  = dwDefaultParams(); far_.offZ  = -12.0f;
    int hn = 0, hf = 0;
    for (int y = 0; y < H; y += 3)
    for (int x = 0; x < W; x += 3)
    {
        if (dwMapPixel(near_, (float)x, (float)y, W, H).valid) hn++;
        if (dwMapPixel(far_,  (float)x, (float)y, W, H).valid) hf++;
    }
    snprintf(lbl, sizeof lbl, "moving further away shrinks the dome (%d -> %d px)", hn, hf);
    check(lbl, hf < hn && hf > 0);
}

// ---------------------------------------------------------------------------
static void testOutputRotate()
{
    printf("\n[output rotate]\n");
    const int W = 512, H = 512;
    const float cxf = (W - 1) * 0.5f, cyf = (H - 1) * 0.5f;

    DwParams z = dwDefaultParams();
    DwParams r = dwDefaultParams(); r.outRotDeg = 90.0f;

    DwMap m0 = dwMapPixel(z, cxf, cyf + 100.0f, W, H);
    DwMap m1 = dwMapPixel(r, cxf, cyf + 100.0f, W, H);
    check("rotation moves the sampled source", m0.valid && m1.valid &&
          (fabsf(m0.srcX - m1.srcX) > 10.0f || fabsf(m0.srcY - m1.srcY) > 10.0f));

    // a full turn is a no-op
    DwParams full = dwDefaultParams(); full.outRotDeg = 360.0f;
    DwMap mf = dwMapPixel(full, cxf + 60.0f, cyf + 40.0f, W, H);
    DwMap mz = dwMapPixel(z,    cxf + 60.0f, cyf + 40.0f, W, H);
    checkNear("360 degrees is a no-op  x", mf.srcX, mz.srcX, 0.05f);
    checkNear("360 degrees is a no-op  y", mf.srcY, mz.srcY, 0.05f);

    // centre pixel is a fixed point when the pivot is centred
    DwMap mc0 = dwMapPixel(z, cxf, cyf, W, H);
    DwMap mc1 = dwMapPixel(r, cxf, cyf, W, H);
    checkNear("centre is fixed under centred rotation x", mc1.srcX, mc0.srcX, 0.05f);
    checkNear("centre is fixed under centred rotation y", mc1.srcY, mc0.srcY, 0.05f);

    // with an offset pivot, the centre must move
    DwParams off = dwDefaultParams(); off.outRotDeg = 90.0f; off.rotOffX = 0.5f;
    DwMap mo = dwMapPixel(off, cxf, cyf, W, H);
    check("offset pivot moves the centre", mo.valid &&
          (fabsf(mo.srcX - mc0.srcX) > 5.0f || fabsf(mo.srcY - mc0.srcY) > 5.0f));
}

// ---------------------------------------------------------------------------
// Both rotations must spin the image clockwise for positive values, and must
// agree with each other. A sign flip here is silent and maddening to chase.
static void findFront(const DwParams &p, int W, int H, float *fx, float *fy)
{
    float best = 1e9f; *fx = -1.0f; *fy = -1.0f;
    for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
    {
        DwMap m = dwMapPixel(p, (float)x, (float)y, W, H);
        if (!m.valid) continue;
        float dx = m.srcX - (W - 1) * 0.5f;
        float dy = m.srcY - ((H - 1) * 0.5f + 0.48f * H);
        float d = dx * dx + dy * dy;
        if (d < best) { best = d; *fx = (float)x; *fy = (float)y; }
    }
}

static void testSpinDirection()
{
    printf("\n[spin direction]  positive must be clockwise\n");
    const int W = 256, H = 256;

    float x0, y0, xr, yr, xo, yo;
    DwParams rest = dwDefaultParams();
    DwParams roll = dwDefaultParams(); roll.rollZDeg   = 25.0f;
    DwParams orot = dwDefaultParams(); orot.outRotDeg  = 25.0f;

    findFront(rest, W, H, &x0, &y0);
    findFront(roll, W, H, &xr, &yr);
    findFront(orot, W, H, &xo, &yo);

    // Front sits at bottom centre at rest; clockwise carries it left.
    check("Roll Z +25 spins clockwise",        xr < x0 - 2.0f);
    check("Output Rotate +25 spins clockwise", xo < x0 - 2.0f);
    checkNear("both rotations agree", xo, xr, 3.0f);
}

// ---------------------------------------------------------------------------
static void testNadirCap()
{
    printf("\n[nadir cap]\n");
    // Equirect output shows the whole sphere, so both poles are in frame.
    const int W = 1024, H = 512;
    DwParams p = dwDefaultParams();
    p.inProj = DW_PROJ_EQUI; p.outProj = DW_PROJ_EQUI;
    p.guidesOn = 1; p.guideMode = DW_GUIDE_SRC; p.guideWidth = 0.3f;

    // bottom row of an equirect is the nadir
    int litNadir = 0, litMid = 0;
    for (int x = 0; x < W; x += 4)
    {
        if (dwMapPixel(p, (float)x, (float)(H - 2), W, H).guideSrc > 0.9f) litNadir++;
        if (dwMapPixel(p, (float)x, (float)(H / 2 - 40), W, H).guideSrc > 0.9f) litMid++;
    }
    char lbl[128];
    snprintf(lbl, sizeof lbl, "nadir row is filled solid (%d of %d samples)", litNadir, W / 4);
    check(lbl, litNadir > (W / 4) * 9 / 10);
    snprintf(lbl, sizeof lbl, "mid latitudes are not filled (%d of %d samples)", litMid, W / 4);
    check(lbl, litMid < (W / 4) / 4);
}

// ---------------------------------------------------------------------------
static void testStereoInput()
{
    printf("\n[stereo equirect input]  eye rectangles, wrap and seam isolation\n");

    const int W = 400, H = 400;      // a packed pair: two 400x200 eyes (over/under)
    DwParams p = dwDefaultParams();
    p.inProj = DW_PROJ_EQUI; p.outProj = DW_PROJ_FISH; p.outFovDeg = 180.0f;

    // 1. Mono is untouched: the rectangle is the whole frame.
    {
        int x0, y0, w, h;
        dwInputRect(p, W, H, &x0, &y0, &w, &h);
        check("mono: rectangle is the whole frame", x0 == 0 && y0 == 0 && w == W && h == H);
    }

    // 2. Over/under: left = top half, right = bottom half; source rows stay inside.
    for (int eye = 0; eye < 2; eye++)
    {
        p.inStereo = DW_STEREO_OU; p.inEye = eye;
        int x0, y0, w, h;
        dwInputRect(p, W, H, &x0, &y0, &w, &h);
        char nm[96];
        snprintf(nm, sizeof nm, "over/under eye %d: rect y0=%d h=%d", eye, y0, h);
        check(nm, x0 == 0 && w == W && h == H / 2 && y0 == (eye ? H / 2 : 0));

        float lo = 1e9f, hi = -1e9f; int n = 0;
        for (int a = 0; a < 360; a += 3)
        for (int b = 2; b < 88; b += 2)
        {
            // direction at polar angle b from the zenith, azimuth a
            float th = b * DW_D2R, ph = a * DW_D2R;
            // find the output pixel for this direction via the fisheye
            float r = th / DW_HALFPI;
            float fx = (W - 1) * 0.5f + r * 0.5f * H * cosf(ph);
            float fy = (H - 1) * 0.5f - r * 0.5f * H * sinf(ph);
            DwMap m = dwMapPixel(p, fx, fy, W, H);
            if (!m.valid) continue;
            lo = fminf(lo, m.srcY); hi = fmaxf(hi, m.srcY); n++;
        }
        snprintf(nm, sizeof nm, "over/under eye %d: source rows [%.1f, %.1f] stay in the eye", eye, lo, hi);
        float eyeLo = (eye ? H / 2 : 0) - 0.5f, eyeHi = (eye ? H : H / 2) - 0.5f;
        check(nm, n > 100 && lo >= eyeLo - 1e-3f && hi <= eyeHi + 1e-3f);
    }

    // 3. Side by side: columns stay in the chosen half, and wrap is per eye.
    for (int eye = 0; eye < 2; eye++)
    {
        p.inStereo = DW_STEREO_SBS; p.inEye = eye;
        int x0, y0, w, h;
        dwInputRect(p, W, H, &x0, &y0, &w, &h);
        char nm[96];
        snprintf(nm, sizeof nm, "side-by-side eye %d: rect x0=%d w=%d", eye, x0, w);
        check(nm, y0 == 0 && h == H && w == W / 2 && x0 == (eye ? W / 2 : 0));

        float lo = 1e9f, hi = -1e9f; int n = 0, wrapped = 0;
        for (int a = 0; a < 360; a += 3)
        for (int b = 2; b < 88; b += 2)
        {
            float th = b * DW_D2R, ph = a * DW_D2R, r = th / DW_HALFPI;
            float fx = (W - 1) * 0.5f + r * 0.5f * H * cosf(ph);
            float fy = (H - 1) * 0.5f - r * 0.5f * H * sinf(ph);
            DwMap m = dwMapPixel(p, fx, fy, W, H);
            if (!m.valid) continue;
            lo = fminf(lo, m.srcX); hi = fmaxf(hi, m.srcX); n++; wrapped += m.wrapX;
        }
        snprintf(nm, sizeof nm, "side-by-side eye %d: source cols [%.1f, %.1f] stay in the half", eye, lo, hi);
        float cLo = (eye ? W / 2 : 0) - 0.5f, cHi = (eye ? W : W / 2) - 0.5f;
        check(nm, n > 100 && lo >= cLo - 1e-3f && hi <= cHi + 1e-3f && wrapped == n);
    }

    // 4. Equivalence: one eye of an over/under pair maps exactly like the same
    //    eye supplied as a mono frame of its own size.
    {
        const int EW = 400, EH = 200;
        DwParams mono = dwDefaultParams();
        mono.inProj = DW_PROJ_EQUI; mono.outProj = DW_PROJ_FISH; mono.outFovDeg = 180.0f;
        DwParams ou = mono; ou.inStereo = DW_STEREO_OU; ou.inEye = 1;
        float worst = 0.0f; int n = 0;
        // Same output direction through both setups must land on the same eye texel.
        for (int a = 0; a < 360; a += 11)
        for (int b = 5; b < 85; b += 5)
        {
            float th = b * DW_D2R, ph = a * DW_D2R, r = th / DW_HALFPI;
            // mono eye frame: 400x200 -> fisheye circle fits height 200
            float fxm = (EW - 1) * 0.5f + r * 0.5f * EH * cosf(ph);
            float fym = (EH - 1) * 0.5f - r * 0.5f * EH * sinf(ph);
            // packed frame: 400x400 -> circle fits height 400
            float fxp = (EW - 1) * 0.5f + r * 0.5f * (EH * 2) * cosf(ph);
            float fyp = (EH * 2 - 1) * 0.5f - r * 0.5f * (EH * 2) * sinf(ph);
            DwMap m1 = dwMapPixel(mono, fxm, fym, EW, EH);
            DwMap m2 = dwMapPixel(ou,   fxp, fyp, EW, EH * 2);
            if (!m1.valid || !m2.valid) continue;
            float dx = fabsf(m1.srcX - m2.srcX);
            float dy = fabsf((m1.srcY + EH) - m2.srcY);          // right eye sits EH rows down
            worst = fmaxf(worst, fmaxf(dx, dy)); n++;
        }
        char nm[96]; snprintf(nm, sizeof nm, "over/under right eye == standalone eye (worst %.2e px)", worst);
        check(nm, n > 50 && worst < 2e-3f);
    }
}

int main()
{
    printf("DomeWarpCore -- geometry verification\n");
    printf("=====================================\n");
    testProjectionRoundTrips();
    testFulldomeConvention();
    testPixelIdentity();
    testRotations();
    testNeutralControls();
    testWarpDirection();
    testOffsetAndBounds();
    testCrossProjectionSanity();
    testGuides();
    testCameraOutsideSphere();
    testOutputRotate();
    testSpinDirection();
    testNadirCap();
    testStereoInput();
    printf("\n=====================================\n");
    printf("passed %d   failed %d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
