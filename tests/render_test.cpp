#include "DomeWarpCore.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>

// synthetic equirect: coloured hemispheres, lat/long grid, front marker
static void makeEquirect(std::vector<unsigned char>& img, int W, int H)
{
    img.assign(W * H * 3, 0);
    for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
    {
        float u = (x + 0.5f) / W * 2.0f - 1.0f;        // -1..1  longitude
        float v = 1.0f - (y + 0.5f) / H * 2.0f;        // -1..1  latitude
        float lamDeg = u * 180.0f, latDeg = v * 90.0f;

        // base: sky above horizon, ground below
        float r, g, b;
        if (latDeg >= 0) { r = 0.15f; g = 0.35f + 0.45f * (latDeg / 90.0f); b = 0.75f; }
        else             { r = 0.35f - 0.18f * (latDeg / 90.0f); g = 0.26f; b = 0.14f; }

        // front quadrant marker (longitude near 0) in red
        if (fabsf(lamDeg) < 20.0f && latDeg > -60.0f && latDeg < 20.0f) { r = 0.85f; g = 0.12f; b = 0.12f; }
        // back in yellow, left green, right magenta
        if (fabsf(fabsf(lamDeg) - 180.0f) < 20.0f && fabsf(latDeg) < 20.0f) { r = 0.9f; g = 0.85f; b = 0.1f; }
        if (fabsf(lamDeg - 90.0f) < 20.0f && fabsf(latDeg) < 20.0f) { r = 0.1f; g = 0.8f; b = 0.3f; }
        if (fabsf(lamDeg + 90.0f) < 20.0f && fabsf(latDeg) < 20.0f) { r = 0.8f; g = 0.2f; b = 0.8f; }

        // 15 degree graticule
        float gl = fmodf(fabsf(lamDeg) + 7.5f, 15.0f) - 7.5f;
        float gt = fmodf(fabsf(latDeg) + 7.5f, 15.0f) - 7.5f;
        float px = 360.0f / W, py = 180.0f / H;
        if (fabsf(gl) < px || fabsf(gt) < py) { r *= 0.35f; g *= 0.35f; b *= 0.35f; }
        // horizon in white
        if (fabsf(latDeg) < py * 1.5f) { r = 1.0f; g = 1.0f; b = 1.0f; }

        int i = (y * W + x) * 3;
        img[i+0] = (unsigned char)(dwClamp(r,0,1) * 255);
        img[i+1] = (unsigned char)(dwClamp(g,0,1) * 255);
        img[i+2] = (unsigned char)(dwClamp(b,0,1) * 255);
    }
}

static void render(const DwParams& p, const std::vector<unsigned char>& src,
                   int SW, int SH, int W, int H, const char* path)
{
    std::vector<unsigned char> out(W * H * 3, 0);
    const int SS = 3;
    for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
    {
        float acc[3] = {0,0,0};
        for (int j = 0; j < SS; j++)
        for (int i = 0; i < SS; i++)
        {
            float fx = x + (i + 0.5f) / SS - 0.5f;
            float fy = y + (j + 0.5f) / SS - 0.5f;
            DwMap m = dwMapPixel(p, fx, fy, W, H);
            if (!m.valid) continue;
            // remap normalised source pixel space onto the real source size
            float sx = m.srcX * (float)SW / (float)W;
            float sy = m.srcY * (float)SH / (float)H;
            int x0 = (int)floorf(sx), y0 = (int)floorf(sy);
            float tx = sx - x0, ty = sy - y0;
            float guideS = m.guideSrc, guideD = m.guideDome;
            for (int c = 0; c < 3; c++)
            {
                float v = 0;
                for (int dy = 0; dy < 2; dy++)
                for (int dx = 0; dx < 2; dx++)
                {
                    int xa = x0 + dx, ya = y0 + dy;
                    xa = ((xa % SW) + SW) % SW;
                    ya = ya < 0 ? 0 : (ya > SH-1 ? SH-1 : ya);
                    float w = (dx ? tx : 1-tx) * (dy ? ty : 1-ty);
                    v += src[(ya*SW+xa)*3+c] * w;
                }
                acc[c] += v;
            }
            const float gc[2][3] = {{31.0f, 90.0f, 255.0f}, {51.0f, 204.0f, 255.0f}};
            for (int gi = 0; gi < 2; gi++)
            {
                float g = gi ? guideD : guideS;
                if (g <= 0.0f) continue;
                for (int c = 0; c < 3; c++)
                {
                    float base = acc[c] / 1.0f;
                    acc[c] = base * (1.0f - g) + gc[gi][c] * g;
                }
            }
        }
        int i = (y * W + x) * 3;
        for (int c = 0; c < 3; c++)
            out[i+c] = (unsigned char)dwClamp(acc[c] / (SS*SS), 0.0f, 255.0f);
    }
    FILE* f = fopen(path, "wb");
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    printf("wrote %s\n", path);
}

int main()
{
    int SW = 1024, SH = 512;
    std::vector<unsigned char> eq;
    makeEquirect(eq, SW, SH);
    { FILE* f = fopen("out_source.ppm","wb"); fprintf(f,"P6\n%d %d\n255\n",SW,SH);
      fwrite(eq.data(),1,eq.size(),f); fclose(f); printf("wrote out_source.ppm\n"); }

    DwParams p = dwDefaultParams();
    p.inProj = DW_PROJ_EQUI; p.outProj = DW_PROJ_FISH;
    render(p, eq, SW, SH, 512, 512, "out_dome.ppm");

    DwParams t = p; t.tiltXDeg = 35.0f;
    render(t, eq, SW, SH, 512, 512, "out_tilt35.ppm");

    DwParams o = p; o.offZ = 0.6f;
    render(o, eq, SW, SH, 512, 512, "out_offsetz.ppm");

    DwParams w = p; w.warpAmt = -0.6f;
    render(w, eq, SW, SH, 512, 512, "out_barrel.ppm");

    DwParams a = p; a.equiOrient = DW_ORIENT_AE;
    render(a, eq, SW, SH, 512, 512, "out_ae.ppm");

    // guides: transformed grid only, so the motion is unambiguous
    DwParams g = p; g.guidesOn = 1; g.guideMode = DW_GUIDE_SRC; g.guideWidth = 1.2f;
    render(g, eq, SW, SH, 512, 512, "g_rest.ppm");
    DwParams g1 = g; g1.tiltXDeg = 30.0f;  render(g1, eq, SW, SH, 512, 512, "g_tilt.ppm");
    DwParams g2 = g; g2.rollZDeg = 25.0f;  render(g2, eq, SW, SH, 512, 512, "g_roll.ppm");
    DwParams g3 = g; g3.warpAmt = -0.7f;   render(g3, eq, SW, SH, 512, 512, "g_warp.ppm");
    DwParams g4 = g; g4.offY = 0.6f;       render(g4, eq, SW, SH, 512, 512, "g_off.ppm");
    return 0;
}
