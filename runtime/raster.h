// raster.h: a small software renderer for the Direct3D 6 style drawing the program does. Our own code.
// It draws triangles into a 16 bit (565) surface with an optional 16 bit depth buffer.
#pragma once
#include <cstdint>
#include <cmath>
#include <cstring>
#include <vector>
#include <algorithm>
#include <map>
#include <array>

#include "rtex.h"

struct RState {
    bool zenable = true, zwrite = true, ablend = false, atest = false;
    int zfunc = 4, srcblend = 2, dstblend = 1, aref = 0, afunc = 8, cull = 3;
    uint32_t tfactor = 0xffffffff;
    int colorop = 4, colorarg1 = 2, colorarg2 = 1, alphaop = 2, alphaarg1 = 2, alphaarg2 = 1;
    bool linear = false;
    bool rhwdepth = true;         // depth comes from the interpolated 1/w (what the PowerVR does), the game's z is ignored; nearer = larger
    bool zinv = true;             // the game clears depth to 0: larger z is nearer (PowerVR style 1/w depth), so compares are mirrored
    int addr = 1;                 // 1 wrap, 3 clamp
};

struct RTarget {
    uint8_t* color = nullptr; int pitch = 0, w = 0, h = 0;
    uint8_t* depth = nullptr; int dpitch = 0;
    int cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;    // clip rectangle (viewport)
};

struct RVert { float x, y, z, rhw, u, v; uint32_t col, spec; };

namespace rast {

static inline uint32_t mul8(uint32_t a, uint32_t b) { uint32_t t = a * b + 128; return (t + (t >> 8)) >> 8; }
static inline bool zcmp(int f, uint32_t z, uint32_t d) {
    switch (f) { case 1: return false; case 2: return z < d; case 3: return z == d; case 4: return z <= d; case 5: return z > d; case 6: return z != d; case 7: return z >= d; default: return true; }
}
static inline uint32_t arg_val(int a, uint32_t diffuse, uint32_t tex, uint32_t tfactor) { return a == 2 ? tex : a == 3 ? tfactor : diffuse; }
static inline uint32_t blend_ch(uint32_t a, uint32_t b, int op) {   // combine one 8 bit channel
    switch (op) {
    case 2: return a; case 3: return b; case 4: return mul8(a, b);
    case 5: return std::min(255u, mul8(a, b) * 2); case 6: return std::min(255u, mul8(a, b) * 4);
    case 7: return std::min(255u, a + b);
    default: return a;
    }
}
static inline uint32_t combine(const RState& s, uint32_t diffuse, uint32_t tex, bool have_tex) {
    if (!have_tex || s.colorop == 1) return diffuse;
    uint32_t a1 = arg_val(s.colorarg1, diffuse, tex, s.tfactor), a2 = arg_val(s.colorarg2, diffuse, tex, s.tfactor);
    uint32_t r = blend_ch((a1 >> 16) & 255, (a2 >> 16) & 255, s.colorop), g = blend_ch((a1 >> 8) & 255, (a2 >> 8) & 255, s.colorop), b = blend_ch(a1 & 255, a2 & 255, s.colorop);
    uint32_t al;
    if (s.alphaop == 1) al = diffuse >> 24;
    else { uint32_t x1 = arg_val(s.alphaarg1, diffuse, tex, s.tfactor) >> 24, x2 = arg_val(s.alphaarg2, diffuse, tex, s.tfactor) >> 24; al = blend_ch(x1, x2, s.alphaop); }
    return (al << 24) | (r << 16) | (g << 8) | b;
}
static inline uint32_t factor(int f, uint32_t src, uint32_t dst, int ch) {   // 8 bit blend factor for channel ch (0 b,1 g,2 r)
    uint32_t sa = src >> 24, sc = (src >> (8 * ch)) & 255, dc = (dst >> (8 * ch)) & 255;
    switch (f) { case 1: return 0; case 2: return 255; case 3: return sc; case 4: return 255 - sc; case 5: return sa; case 6: return 255 - sa; case 9: return dc; case 10: return 255 - dc; default: return 255; }
}
static inline uint16_t pack565(uint32_t r, uint32_t g, uint32_t b) { return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); }

static inline void shade(const RTarget& t, const RState& s, const RTex* tx, int x, int y, float zf, float u, float v, uint32_t col) {
    uint16_t* cp = (uint16_t*)(t.color + y * t.pitch) + x;
    uint16_t* dp = t.depth ? (uint16_t*)(t.depth + y * t.dpitch) + x : nullptr;
    uint32_t zi = (uint32_t)(std::min(1.f, std::max(0.f, zf)) * 65535.f);
    if (s.zenable && dp && !zcmp(s.zinv ? (s.zfunc == 2 ? 5 : s.zfunc == 4 ? 7 : s.zfunc == 5 ? 2 : s.zfunc == 7 ? 4 : s.zfunc) : s.zfunc, zi, *dp)) { g_px_z++; return; }
    uint32_t texel = 0xffffffff; bool have = tx && tx->p;
    if (have) {
        float fu = u * tx->w, fv = v * tx->h;
        int ix = (int)std::floor(fu), iy = (int)std::floor(fv);
        if (s.addr == 3) { ix = std::min(std::max(ix, 0), tx->w - 1); iy = std::min(std::max(iy, 0), tx->h - 1); }
        else { ix %= tx->w; iy %= tx->h; if (ix < 0) ix += tx->w; if (iy < 0) iy += tx->h; }
        texel = tx->fetch(ix, iy);
        if (!tx->has_alpha) texel |= 0xff000000;
    }
    uint32_t px = combine(s, col, texel, have);
    if (s.atest) { uint32_t a = px >> 24, r = s.aref; bool ok; switch (s.afunc) { case 1: ok = false; break; case 2: ok = a < r; break; case 3: ok = a == r; break; case 4: ok = a <= r; break; case 5: ok = a > r; break; case 6: ok = a != r; break; case 7: ok = a >= r; break; default: ok = true; } if (!ok) { g_px_a++; return; } }
    if (s.ablend && (s.srcblend == 5 || s.srcblend == 6) && (px >> 24) == 0) return;   // fully transparent: leaves neither colour nor depth (the menu frame covers the whole screen)
    g_px_ok++;
    uint32_t pr = (px >> 16) & 255, pg = (px >> 8) & 255, pb = px & 255;
    if (s.ablend) {
        uint16_t d = *cp; uint32_t dr = ((d >> 8) & 0xf8) | ((d >> 13) & 7), dg = ((d >> 3) & 0xfc) | ((d >> 9) & 3), db = ((d << 3) & 0xf8) | ((d >> 2) & 7);
        uint32_t dst = (dr << 16) | (dg << 8) | db;
        uint32_t rr = std::min(255u, mul8(pr, factor(s.srcblend, px, dst, 2)) + mul8(dr, factor(s.dstblend, px, dst, 2)));
        uint32_t gg = std::min(255u, mul8(pg, factor(s.srcblend, px, dst, 1)) + mul8(dg, factor(s.dstblend, px, dst, 1)));
        uint32_t bb = std::min(255u, mul8(pb, factor(s.srcblend, px, dst, 0)) + mul8(db, factor(s.dstblend, px, dst, 0)));
        pr = rr; pg = gg; pb = bb;
    }
    *cp = pack565(pr, pg, pb);
    if (s.zenable && s.zwrite && dp && !(s.ablend && s.dstblend == 2)) *dp = (uint16_t)zi;   // additive glows do not write depth (the console sorted them behind solid geometry)
}

static void triangle(const RTarget& t, const RState& s, const RTex* tx, const RVert& a, const RVert& b0, const RVert& c0) {
    float area = (b0.x - a.x) * (c0.y - a.y) - (c0.x - a.x) * (b0.y - a.y);
    if (area == 0) return;
    if (s.cull == 2 && area > 0) return;
    if (s.cull == 3 && area < 0) return;
    // inside test below needs a positive area: swap two corners when it is negative
    const RVert& b = area > 0 ? b0 : c0; const RVert& c = area > 0 ? c0 : b0;
    if (area < 0) area = -area;
    auto owns = [](float dx, float dy) { return dy < 0 || (dy == 0 && dx > 0); };   // top-left fill rule: shared edges are drawn once
    bool own0 = owns(c.x - b.x, c.y - b.y), own1 = owns(a.x - c.x, a.y - c.y), own2 = owns(b.x - a.x, b.y - a.y);
    int x0 = std::max(t.cx0, (int)std::floor(std::min({ a.x, b.x, c.x }))), x1 = std::min(t.cx1 - 1, (int)std::ceil(std::max({ a.x, b.x, c.x })));
    int y0 = std::max(t.cy0, (int)std::floor(std::min({ a.y, b.y, c.y }))), y1 = std::min(t.cy1 - 1, (int)std::ceil(std::max({ a.y, b.y, c.y })));
    if (x0 > x1 || y0 > y1) return;
    float inv = 1.f / area;
    // edge functions as planes: e = K + px * Ax + py * Ay
    const float Ax0 = b.y - c.y, Ay0 = c.x - b.x, K0 = b.x * c.y - c.x * b.y;
    const float Ax1 = c.y - a.y, Ay1 = a.x - c.x, K1 = c.x * a.y - a.x * c.y;
    const float Ax2 = -Ax0 - Ax1;
    const bool have_tx = tx && tx->p;
    const bool flat = (a.col == b.col && b.col == c.col);
    const bool persp = a.rhw > 0 && b.rhw > 0 && c.rhw > 0;
    // attribute deltas relative to vertex c: f = fc + w0 * (fa - fc) + w1 * (fb - fc)
    const float drhw0 = a.rhw - c.rhw, drhw1 = b.rhw - c.rhw, dz0 = a.z - c.z, dz1 = b.z - c.z;
    const float uo_a = persp ? a.u * a.rhw : a.u, uo_b = persp ? b.u * b.rhw : b.u, uo_c = persp ? c.u * c.rhw : c.u;
    const float vo_a = persp ? a.v * a.rhw : a.v, vo_b = persp ? b.v * b.rhw : b.v, vo_c = persp ? c.v * c.rhw : c.v;
    const float du0 = uo_a - uo_c, du1 = uo_b - uo_c, dv0 = vo_a - vo_c, dv1 = vo_b - vo_c;
    float ca[4], cb[4], cc[4];
    for (int k = 0; k < 4; k++) { ca[k] = (float)((a.col >> (8 * k)) & 255); cb[k] = (float)((b.col >> (8 * k)) & 255); cc[k] = (float)((c.col >> (8 * k)) & 255); }
    for (int y = y0; y <= y1; y++) {
        const float py = y + 0.5f;
        const float base0 = K0 + Ay0 * py, base1 = K1 + Ay1 * py, base2 = area - base0 - base1;
        // the span of x where all three edge functions can be >= 0 (one pixel of margin, the exact test follows)
        float xs = (float)x0, xe = (float)x1; bool empty = false;
        const float bases[3] = { base0, base1, base2 }, axs[3] = { Ax0, Ax1, Ax2 };
        for (int k = 0; k < 3; k++) {
            if (axs[k] > 1e-9f) xs = std::max(xs, std::floor(-bases[k] / axs[k] - 0.5f) - 1.f);
            else if (axs[k] < -1e-9f) xe = std::min(xe, std::ceil(-bases[k] / axs[k] - 0.5f) + 1.f);
            else if (bases[k] < -1e-3f) { empty = true; break; }
        }
        if (empty) continue;
        int xa = std::max(x0, (int)xs), xb = std::min(x1, (int)xe);
        for (int x = xa; x <= xb; x++) {
            const float px = x + 0.5f;
            float e0 = base0 + Ax0 * px, e1 = base1 + Ax1 * px;
            float e2 = area - e0 - e1;
            if (e0 < 0 || e1 < 0 || e2 < 0) continue;
            if ((e0 == 0 && !own0) || (e1 == 0 && !own1) || (e2 == 0 && !own2)) continue;
            const float w0 = e0 * inv, w1 = e1 * inv;
            float z = c.z + w0 * dz0 + w1 * dz1;
            if (s.rhwdepth) { float rh = c.rhw + w0 * drhw0 + w1 * drhw1; z = rh > 1e-6f ? std::min(1.f, std::max(0.f, (std::log2(rh) + 12.f) / 30.f)) : 0.f; }
            float u = 0, v = 0;
            if (have_tx) {
                const float uo = uo_c + w0 * du0 + w1 * du1, vo = vo_c + w0 * dv0 + w1 * dv1;
                if (persp) { float rhw = c.rhw + w0 * drhw0 + w1 * drhw1; float k = 1.f / rhw; u = uo * k; v = vo * k; }
                else { u = uo; v = vo; }
            }
            uint32_t col;
            if (flat) col = a.col;
            else {
                col = 0;
                for (int k = 0; k < 4; k++) { float f = cc[k] + w0 * (ca[k] - cc[k]) + w1 * (cb[k] - cc[k]); col |= (uint32_t)std::min(255.f, std::max(0.f, f + 0.5f)) << (8 * k); }
            }
            shade(t, s, tx, x, y, z, u, v, col);
        }
    }
}

static void clear(const RTarget& t, bool do_color, bool do_z, uint32_t argb, float z, int rx0, int ry0, int rx1, int ry1) {
    rx0 = std::max(rx0, 0); ry0 = std::max(ry0, 0); rx1 = std::min(rx1, t.w); ry1 = std::min(ry1, t.h);
    uint16_t c = pack565((argb >> 16) & 255, (argb >> 8) & 255, argb & 255), zz = (uint16_t)(std::min(1.f, std::max(0.f, z)) * 65535.f);
    for (int y = ry0; y < ry1; y++) for (int x = rx0; x < rx1; x++) {
        if (do_color && t.color) ((uint16_t*)(t.color + y * t.pitch))[x] = c;
        if (do_z && t.depth) ((uint16_t*)(t.depth + y * t.dpitch))[x] = zz;
    }
}
}  // namespace rast
