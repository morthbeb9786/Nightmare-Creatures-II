#include <atomic>
#include <algorithm>
#include "movie.h"
#include "display.h"
#include "gpu.h"
#include "menu.h"
#include "pad.h"
#include "vmu.h"
extern volatile int g_shotlog;
extern volatile int g_shot_n;
#include <chrono>
#include <thread>
#include <mutex>
// com.cpp: host objects with COM style function tables for the DirectX era interfaces the program uses
// (DirectDraw, Direct3D, DirectSound, DirectInput, Maple). Written from the public interface layouts.
// Every method that is not written yet reports its name and stops, so the program shows what it needs.
#include "host.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

struct Iface {
    std::string name;
    uint32_t iid[4];                 // GUID as four little endian words
    std::vector<std::string> methods;
    uint32_t vtbl = 0;               // guest address of the table
};
struct Obj { Iface* iface; int refs; void* data; };

static std::vector<Iface*> g_ifaces;
static std::map<uint32_t, Obj> g_objs;        // guest object address -> info
static std::map<std::string, HleFn> g_methods; // "Interface::Method" -> implementation

static Iface* iface_by_name(const std::string& n) { for (auto* i : g_ifaces) if (i->name == n) return i; return nullptr; }
static Iface* iface_by_iid(const uint32_t* g) { for (auto* i : g_ifaces) if (!memcmp(i->iid, g, 16)) return i; return nullptr; }

static uint32_t guid_word(uint32_t a, int k) { return rd32(a + 4 * k); }

static void define(const char* name, uint32_t d1, uint16_t d2, uint16_t d3, const char* d4hex, std::vector<std::string> methods, size_t total) {
    Iface* i = new Iface; i->name = name;
    uint8_t d4[8]; for (int k = 0; k < 8; k++) { unsigned v; sscanf(d4hex + 2 * k, "%2x", &v); d4[k] = (uint8_t)v; }
    uint8_t raw[16]; memcpy(raw, &d1, 4); memcpy(raw + 4, &d2, 2); memcpy(raw + 6, &d3, 2); memcpy(raw + 8, d4, 8);
    memcpy(i->iid, raw, 16);
    i->methods = methods;
    for (size_t k = methods.size(); k < total; k++) i->methods.push_back("method" + std::to_string(k));
    g_ifaces.push_back(i);
}

static void com_dispatch(Cpu& c) {
    auto it = g_methods.find(g_cur_name);
    if (it != g_methods.end()) { it->second(c); return; }
    fprintf(stderr, "\nUNIMPLEMENTED COM METHOD: %s\n this=%08x args r5=%08x r6=%08x r7=%08x  sp=%08x  return to %08x\n", g_cur_name, c.r[4], c.r[5], c.r[6], c.r[7], c.r[15], c.pr);
    fprintf(stderr, " stack: "); for (int i = 0; i < 6; i++) fprintf(stderr, "%08x ", rd32(c.r[15] + 4 * i)); fprintf(stderr, "\n");
    exit(3);
}

static uint32_t make_vtbl(Iface* i) {
    if (i->vtbl) return i->vtbl;
    uint32_t t = gmalloc((uint32_t)i->methods.size() * 4);
    for (size_t k = 0; k < i->methods.size(); k++) {
        std::string nm = i->name + "::" + i->methods[k];
        wr32(t + 4 * (uint32_t)k, host_make_stub(nm.c_str(), com_dispatch));
    }
    i->vtbl = t; return t;
}

// create an object of the named interface; returns its guest address
static uint32_t com_new(const char* iface, void* data = nullptr) {
    Iface* i = iface_by_name(iface);
    if (!i) { fprintf(stderr, "internal: no interface %s\n", iface); exit(1); }
    uint32_t o = gmalloc(16); memset(G + o, 0, 16);
    wr32(o, make_vtbl(i));
    g_objs[o] = Obj{ i, 1, data };
    return o;
}

static void com_method(const char* name, HleFn fn) { g_methods[name] = fn; }

// ---- IUnknown for every interface ---------------------------------------------------------------------
static void unk_qi(Cpu& c) {
    uint32_t guid = ARG(1), out = ARG(2);
    uint32_t g[4] = { guid_word(guid, 0), guid_word(guid, 1), guid_word(guid, 2), guid_word(guid, 3) };
    Iface* i = iface_by_iid(g);
    if (!i) {
        fprintf(stderr, "[com] QueryInterface on %s for an unknown interface %08x-%04x-%04x-%02x%02x%02x%02x%02x%02x%02x%02x -> not supported\n",
                g_objs.count(ARG(0)) ? g_objs[ARG(0)].iface->name.c_str() : "?", g[0], g[1] & 0xffff, g[1] >> 16,
                g[2] & 0xff, (g[2] >> 8) & 0xff, (g[2] >> 16) & 0xff, g[2] >> 24, g[3] & 0xff, (g[3] >> 8) & 0xff, (g[3] >> 16) & 0xff, g[3] >> 24);
        wr32(out, 0); RET(0x80004002u); return;
    }
    uint32_t o = com_new(i->name.c_str(), g_objs.count(ARG(0)) ? g_objs[ARG(0)].data : nullptr);
    if (g_trace) fprintf(stderr, "[com] QueryInterface(%s) -> %s object %08x\n", g_objs.count(ARG(0)) ? g_objs[ARG(0)].iface->name.c_str() : "?", i->name.c_str(), o);
    wr32(out, o); RET(0);
}
static void unk_addref(Cpu& c) { auto it = g_objs.find(ARG(0)); RET(it == g_objs.end() ? 1 : ++it->second.refs); }
static void unk_release(Cpu& c) {
    auto it = g_objs.find(ARG(0));
    if (it == g_objs.end()) { RET(0); return; }
    int r = --it->second.refs;
    if (r <= 0) { gfree(ARG(0)); g_objs.erase(it); r = 0; }
    RET(r);
}

// ---- DirectDraw 4 -------------------------------------------------------------------------------------
static const uint32_t SURFDESC2_SIZE = 124;
static void fill_mode_desc(uint32_t d, uint32_t w, uint32_t h, uint32_t bpp) {
    memset(G + d, 0, SURFDESC2_SIZE);
    wr32(d, SURFDESC2_SIZE);
    wr32(d + 4, 0x2 | 0x4 | 0x8 | 0x1000 | 0x40000);      // height, width, pitch, pixel format, refresh rate
    wr32(d + 8, h); wr32(d + 12, w); wr32(d + 16, w * bpp / 8); wr32(d + 24, 60);
    uint32_t pf = d + 72;
    wr32(pf, 32); wr32(pf + 4, 0x40 /* DDPF_RGB */); wr32(pf + 12, bpp);
    if (bpp == 16) { wr32(pf + 16, 0xF800); wr32(pf + 20, 0x07E0); wr32(pf + 24, 0x001F); }
    else { wr32(pf + 16, 0xFF0000); wr32(pf + 20, 0xFF00); wr32(pf + 24, 0xFF); }
}
static void dd4_EnumDisplayModes(Cpu& c) {
    uint32_t ctx = ARG(3), cb = STACKARG(0);
    // the console's own mode: 640x480, 16 bits per pixel
    uint32_t d = gmalloc(SURFDESC2_SIZE);
    fill_mode_desc(d, 640, 480, 16);
    guest_call(c, cb, d, ctx);
    gfree(d);
    RET(0);
}

// ---- surfaces -----------------------------------------------------------------------------------------
struct Surf {
    uint32_t w = 0, h = 0, bpp = 16, pitch = 0, mem = 0, caps = 0;
    uint32_t pf[8] = {};              // DDPIXELFORMAT (8 words)
    Surf* back = nullptr;             // for a flipping primary surface
    bool primary = false;
    Surf* z = nullptr;                // attached depth buffer
};
static uint32_t g_mode_w = 640, g_mode_h = 480, g_mode_bpp = 16;
static Surf* g_primary = nullptr;
uint64_t g_flips = 0;
static uint64_t g_px_ok = 0, g_px_z = 0, g_px_a = 0;
static uint64_t g_dbg_draws = 0, g_dbg_last = 0, g_dbg_clears = 0;
static Surf* surf_of(uint32_t obj) { auto it = g_objs.find(obj); return it == g_objs.end() ? nullptr : (Surf*)it->second.data; }
static const char* surf_iface = "IDirectDrawSurface4";

static void mode_pf(uint32_t* pf) {
    memset(pf, 0, 32); pf[0] = 32; pf[1] = 0x40; pf[3] = g_mode_bpp;
    if (g_mode_bpp == 16) { pf[4] = 0xF800; pf[5] = 0x07E0; pf[6] = 0x001F; } else { pf[4] = 0xFF0000; pf[5] = 0xFF00; pf[6] = 0xFF; }
}
static Surf* make_surface(uint32_t w, uint32_t h, const uint32_t* pf, uint32_t caps) {
    Surf* s = new Surf; s->w = w; s->h = h; s->caps = caps;
    memcpy(s->pf, pf, 32); s->bpp = pf[3] ? pf[3] : 16;
    s->pitch = (w * s->bpp / 8 + 3) & ~3u;
    // A surface with a FOURCC format (the game's movie surface) is cleared by the game over far more bytes than width*height*2:
    // on Windows that overwrote whatever lay behind it in the heap (the load-game data among it). Give it a large, clean block.
    const bool fourcc = pf[3] == 0 && pf[2] != 0 && !(caps & 0x200);
    const uint32_t bytes = fourcc ? (8u << 20) : s->pitch * h;      // the game's clear writes about 4.7 MB into it; 8 MB leaves room
    s->mem = gmalloc(bytes); memset(G + s->mem, 0, bytes);
    return s;
}
static void dd4_GetCaps(Cpu& c) {
    for (uint32_t k = 0; k < 2; k++) {
        uint32_t d = k == 0 ? ARG(1) : ARG(2);
        if (!d) continue;
        uint32_t size = rd32(d); if (size < 64 || size > 1024) size = 380;
        memset(G + d, 0, size); wr32(d, size);
        wr32(d + 4, 0x1 /* DDCAPS_3D */ | 0x40 /* DDCAPS_BLT */);   // never DDCAPS_NOHARDWARE (0x2000000): the game refuses to start with it
        wr32(d + 56, 0x400);                    // 16 bit depth buffers
        wr32(d + 60, 8 * 1024 * 1024); wr32(d + 64, 6 * 1024 * 1024);   // video memory total / free
    }
    RET(0);
}
static void dd4_GetAvailableVidMem(Cpu& c) { if (ARG(2)) wr32(ARG(2), 8 * 1024 * 1024); if (ARG(3)) wr32(ARG(3), 6 * 1024 * 1024); RET(0); }
static void ok0(Cpu& c) { RET(0); }
static void sf_AddAttached(Cpu& c) { Surf* s = surf_of(ARG(0)); Surf* a = surf_of(ARG(1)); if (s && a && (a->caps & 0x20000)) { if (s->back) s->back->z = a; else s->z = a; } RET(0); }
static void dd4_SetDisplayMode(Cpu& c) { g_mode_w = ARG(1); g_mode_h = ARG(2); g_mode_bpp = ARG(3); fprintf(stderr, "[dd] display mode %ux%ux%u\n", g_mode_w, g_mode_h, g_mode_bpp); RET(0); }
static void dd4_GetDisplayMode(Cpu& c) { fill_mode_desc(ARG(1), g_mode_w, g_mode_h, g_mode_bpp); RET(0); }
static void dd4_CreateSurface(Cpu& c) {
    uint32_t d = ARG(1), out = ARG(2);
    uint32_t flags = rd32(d + 4), caps = rd32(d + 104);
    uint32_t w = (flags & 4) ? rd32(d + 12) : g_mode_w, h = (flags & 2) ? rd32(d + 8) : g_mode_h;
    uint32_t pf[8]; if (flags & 0x1000) memcpy(pf, G + d + 72, 32); else mode_pf(pf);
    Surf* s;
    if (caps & 0x200) {                                  // primary surface: the screen
        s = make_surface(g_mode_w, g_mode_h, pf[3] ? pf : (mode_pf(pf), pf), caps); s->primary = true; g_primary = s;
        if ((flags & 0x20) && rd32(d + 20) > 0) { s->back = make_surface(g_mode_w, g_mode_h, pf, 0x4 | 0x20 /*...*/); }
    } else s = make_surface(w, h, pf, caps);
    if (!(flags & 0x1000) && (caps & 0x1000)) { /* texture without a format: keep the display format */ }
    if (flags & 0x1000) fprintf(stderr, "[dd]   pf: flags=%x fourcc=%08x bpp=%u masks=%x %x %x %x\n", pf[1], pf[2], pf[3], pf[4], pf[5], pf[6], pf[7]);
    fprintf(stderr, "[dd] CreateSurface %ux%u %ubpp caps=%08x flags=%08x%s%s -> mem %08x\n", s->w, s->h, s->bpp, caps, flags, s->primary ? " PRIMARY" : "", s->back ? " +backbuffer" : "", s->mem);
    wr32(out, com_new(surf_iface, s)); RET(0);
}
static void sf_GetAttachedSurface(Cpu& c) {
    Surf* s = surf_of(ARG(0)); uint32_t caps = rd32(ARG(1));
    if (s && s->back && (caps & 0x4)) { wr32(ARG(2), com_new(surf_iface, s->back)); RET(0); return; }
    wr32(ARG(2), 0); RET(0x887602F2u);                    // DDERR_NOTFOUND
}
static bool gpu_is_target(Surf* s);                                       // d3d_dev.inc side: the back buffer, when the GPU renderer is drawing it
static void gpu_draw_rect(Surf* src, const uint16_t* m565, int mw, int mh, long ser, float sl, float st, float sr, float sb, float dl, float dt, float dr, float db);
static void sf_Lock(Cpu& c) {
    Surf* s = surf_of(ARG(0)); uint32_t rect = ARG(1), d = ARG(2);
    if (!s) { RET(0x88760005u); return; }
    uint32_t sz = rd32(d); if (sz < 100) sz = SURFDESC2_SIZE;
    if (gpu_is_target(s)) { static int n = 0; if (n++ < 5) fprintf(stderr, "[gpu] WARNING: the game locks the back buffer for direct pixel access (not shown in GPU mode)\n"); }
    memset(G + d, 0, sz); wr32(d, sz);
    uint32_t off = 0; if (rect) off = rd32(rect + 4) * s->pitch + rd32(rect) * s->bpp / 8;
    wr32(d + 4, 0x2 | 0x4 | 0x8 | 0x800 | 0x1000); wr32(d + 8, s->h); wr32(d + 12, s->w); wr32(d + 16, s->pitch); wr32(d + 36, s->mem + off);
    memcpy(G + d + 72, s->pf, 32);
    RET(0);
}
static void sf_GetSurfaceDesc(Cpu& c) {
    Surf* s = surf_of(ARG(0)); uint32_t d = ARG(1); if (!s) { RET(0x88760005u); return; }
    uint32_t sz = rd32(d); if (sz < 100) sz = SURFDESC2_SIZE; memset(G + d, 0, sz); wr32(d, sz);
    wr32(d + 4, 0x1 | 0x2 | 0x4 | 0x8 | 0x1000); wr32(d + 8, s->h); wr32(d + 12, s->w); wr32(d + 16, s->pitch); memcpy(G + d + 72, s->pf, 32); wr32(d + 104, s->caps);
    RET(0);
}
static void sf_GetPixelFormat(Cpu& c) { Surf* s = surf_of(ARG(0)); if (!s) { RET(0x88760005u); return; } memcpy(G + ARG(1), s->pf, 32); RET(0); }
static void sf_Blt_impl(Cpu& c);
static void sf_Blt(Cpu& c) { auto t0 = std::chrono::steady_clock::now(); sf_Blt_impl(c); g_perf_blt_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); }
static void sf_Blt_impl(Cpu& c) {
    Surf* dst = surf_of(ARG(0)); uint32_t drect = ARG(1); Surf* src = surf_of(ARG(2)); uint32_t srect = ARG(3), flags = STACKARG(0), fx = STACKARG(1);
    if (!dst) { RET(0x88760005u); return; }
    uint32_t dl = 0, dt = 0, dr = dst->w, db = dst->h;
    if (drect) { dl = rd32(drect); dt = rd32(drect + 4); dr = rd32(drect + 8); db = rd32(drect + 12); }
    const bool gpu_dst = gpu_is_target(dst);
    if (gpu_dst && (flags & 0x400)) {                      // colour fill of the back buffer, done by the GPU renderer
        uint32_t col = fx ? rd32(fx + 80) : 0;
        uint32_t argb = dst->bpp == 16 ? (((col >> 11) & 31) * 255 / 31 << 16) | (((col >> 5) & 63) * 255 / 63 << 8) | ((col & 31) * 255 / 31) : (col & 0xffffff);
        gpu_clear(true, false, argb, (int)dl, (int)dt, (int)std::min(dr, dst->w), (int)std::min(db, dst->h));
        RET(0); return;
    }
    if (flags & 0x400) {                                  // colour fill
        uint32_t col = fx ? rd32(fx + 80) : 0;
        for (uint32_t y = dt; y < db && y < dst->h; y++) for (uint32_t x = dl; x < dr && x < dst->w; x++) {
            uint32_t a = dst->mem + y * dst->pitch + x * dst->bpp / 8;
            if (dst->bpp == 16) wr16(a, col); else wr32(a, col);
        }
        RET(0); return;
    }
    if (src && src->pf[2] == 0x30594344u && (src->pf[1] & 4)) {   // "DCY0": the game's movie surface; show the host-decoded picture instead
        std::vector<uint8_t> rgb; int mw = 0, mh = 0; long ser = -1;
        if (movie_current_frame(rgb, mw, mh, ser)) {
            if (gpu_dst) {
                static thread_local std::vector<uint16_t> m565; m565.resize((size_t)mw * mh);
                for (size_t i = 0; i < m565.size(); i++) { const uint8_t* px = &rgb[i * 3]; m565[i] = (uint16_t)(((px[0] >> 3) << 11) | ((px[1] >> 2) << 5) | (px[2] >> 3)); }
                gpu_draw_rect(src, m565.data(), mw, mh, ser, 0, 0, (float)mw, (float)mh, (float)dl, (float)dt, (float)(dr > dl ? dr : dst->w), (float)(db > dt ? db : dst->h));
                RET(0); return;
            }
            uint32_t W = dr > dl ? dr - dl : dst->w, H = db > dt ? db - dt : dst->h;
            for (uint32_t y = 0; y < H && dt + y < dst->h; y++) {
                const uint8_t* row = &rgb[(size_t)((uint64_t)y * mh / H) * mw * 3];
                for (uint32_t x = 0; x < W && dl + x < dst->w; x++) {
                    const uint8_t* px = row + (size_t)((uint64_t)x * mw / W) * 3;
                    uint32_t a = dst->mem + (dt + y) * dst->pitch + (dl + x) * dst->bpp / 8;
                    if (dst->bpp == 16) wr16(a, ((px[0] >> 3) << 11) | ((px[1] >> 2) << 5) | (px[2] >> 3));
                    else wr32(a, 0xff000000u | (px[0] << 16) | (px[1] << 8) | px[2]);
                }
            }
            RET(0); return;
        }
    }
    if (src && getenv("NMCII_BLTLOG")) {
        uint64_t sum = 0; unsigned nz = 0; for (uint32_t i = 0; i < src->pitch * src->h; i += 2) { uint16_t v = rd16(src->mem + i); sum += v; nz += v != 0 && v != 0xffff; }
        fprintf(stderr, "[blt] dst %ux%u(%u) src %ux%u(%u) mem=%x caps=%x srect=%d,%d,%d,%d drect=%u,%u,%u,%u nonzero-nonwhite=%u first=%04x\n", dst->w, dst->h, dst->bpp, src->w, src->h, src->bpp, src->mem, src->caps,
            srect ? (int)rd32(srect) : -1, srect ? (int)rd32(srect + 4) : -1, srect ? (int)rd32(srect + 8) : -1, srect ? (int)rd32(srect + 12) : -1, dl, dt, dr, db, nz, rd16(src->mem));
    }
    if (src && getenv("NMCII_BLTDUMP")) { static int n = 0; if (++n == atoi(getenv("NMCII_BLTDUMP"))) { FILE* f = fopen("/tmp/blt.ppm", "wb"); fprintf(f, "P6\n512 512\n255\n"); for (int y = 0; y < 512; y++) for (int x = 0; x < 512; x++) { uint16_t v = rd16(src->mem + y * src->pitch + x * 2); fputc((v >> 11) << 3, f); fputc(((v >> 5) & 63) << 2, f); fputc((v & 31) << 3, f); } fclose(f); f = fopen("/tmp/blt.raw", "wb"); fwrite(G + src->mem, 1, src->pitch * src->h, f); fclose(f); } }
    if (src && gpu_dst) {                                  // a surface copied onto the back buffer: draw it as a rectangle
        uint32_t sl = 0, st = 0, sr = src->w, sb = src->h; if (srect) { sl = rd32(srect); st = rd32(srect + 4); sr = rd32(srect + 8); sb = rd32(srect + 12); }
        gpu_draw_rect(src, nullptr, 0, 0, 0, (float)sl, (float)st, (float)sr, (float)sb, (float)dl, (float)dt, (float)dr, (float)db);
        { static int n = 0; if (n++ < 6) fprintf(stderr, "[gpu] Blt onto the back buffer: src %ux%u rect %u,%u,%u,%u -> %u,%u,%u,%u\n", src->w, src->h, sl, st, sr, sb, dl, dt, dr, db); }
        RET(0); return;
    }
    if (src) {
        uint32_t sl = 0, st = 0; if (srect) { sl = rd32(srect); st = rd32(srect + 4); }
        uint32_t w = dr - dl, h = db - dt;
        for (uint32_t y = 0; y < h && dt + y < dst->h && st + y < src->h; y++) {
            uint32_t bytes = w * dst->bpp / 8;
            memmove(G + dst->mem + (dt + y) * dst->pitch + dl * dst->bpp / 8, G + src->mem + (st + y) * src->pitch + sl * src->bpp / 8, bytes);
        }
    }
    RET(0);
}
static void sf_BltFast(Cpu& c) {
    Surf* dst = surf_of(ARG(0)); uint32_t dx = ARG(1), dy = ARG(2); Surf* src = surf_of(ARG(3)); uint32_t srect = STACKARG(0);
    if (!dst || !src) { RET(0x88760005u); return; }
    uint32_t sl = 0, st = 0, sr = src->w, sb = src->h; if (srect) { sl = rd32(srect); st = rd32(srect + 4); sr = rd32(srect + 8); sb = rd32(srect + 12); }
    if (gpu_is_target(dst)) { gpu_draw_rect(src, nullptr, 0, 0, 0, (float)sl, (float)st, (float)sr, (float)sb, (float)dx, (float)dy, (float)(dx + sr - sl), (float)(dy + sb - st)); RET(0); return; }
    for (uint32_t y = 0; y < sb - st && dy + y < dst->h; y++)
        memmove(G + dst->mem + (dy + y) * dst->pitch + dx * dst->bpp / 8, G + src->mem + (st + y) * src->pitch + sl * src->bpp / 8, (sr - sl) * dst->bpp / 8);
    RET(0);
}
static void sf_GetCaps(Cpu& c) { Surf* s = surf_of(ARG(0)); if (ARG(1)) { memset(G + ARG(1), 0, 16); wr32(ARG(1), s ? s->caps : 0); } RET(0); }
// ---- debug tools: F9 = save a snapshot of the game's memory, watch.txt = log every write into one address range ----
uint32_t g_wlo = 0, g_wlen = 0;
static bool g_findmode = false;
void watch_hit(uint32_t a, uint32_t v, int size) {
    static int n = 0; if (n >= 20000) return;
    static uint32_t last[256]; static bool seen[256];
    if (size == 4 && ((a - g_wlo) >> 2) < 256) { unsigned i = (a - g_wlo) >> 2; if (seen[i] && last[i] == v) return; seen[i] = true; last[i] = v; }   // only log changes
    if (g_findmode && v == 0) return;   // the player record is cleared and rewritten every frame; only the real values matter
    n++;
    float f; memcpy(&f, &v, 4);
    fprintf(stderr, "[watch] flip %llu addr %08x <- %08x (%g) size %d  calls (newest first):", (unsigned long long)g_flips, a, v, f, size);
    for (int i = 0; i < 8; i++) fprintf(stderr, " %x", t_ring[(t_ringn - 1 - i) & 255]);
    if (g_findmode && a == g_wlo) {   // who called whom: code addresses found on the guest stack (return addresses, newest frame first)
        uint32_t sp = guest_sp(); fprintf(stderr, "  stack:");
        if (sp >= 0x300000 && sp < 0x500000) for (uint32_t k = 0, shown = 0; k < 160 && shown < 28; k++) { uint32_t w = rd32(sp + 4 * k); if (w >= 0x10000 && w < 0x390000 && !(w & 1)) { fprintf(stderr, " %x", w); shown++; } }
    }
    fprintf(stderr, "\n");
}
static void load_watch() {
    FILE* f = fopen("watch.txt", "r"); g_wlen = 0; if (!f) { fprintf(stderr, "[watch] no watch.txt\n"); return; }
    char line[200];
    while (fgets(line, sizeof line, f)) { if (line[0] == '#' || line[0] == ';') continue; unsigned lo, len; if (sscanf(line, " %x %x", &lo, &len) == 2 && len) { g_wlo = lo; g_wlen = len; fprintf(stderr, "[watch] watching %08x, %x bytes\n", lo, len); break; } }
    fclose(f);
}
static void guest_snapshot() {
    static int n = 0; ++n; char name[64]; snprintf(name, sizeof name, "snapshots/snap_%03d.bin", n);
    FILE* f = fopen(name, "wb"); if (!f) { system("mkdir snapshots 2>nul"); f = fopen(name, "wb"); }
    if (!f) { fprintf(stderr, "[snap] cannot write %s\n", name); return; }
    uint32_t top = guest_heap_top(), hd[4] = { 0x4e534e43u, (uint32_t)g_flips, 2, 0 };
    uint32_t reg[4] = { 0x10000u, 0x500000u - 0x10000u, GUEST_HEAP_BASE, top - GUEST_HEAP_BASE };
    fwrite(hd, 4, 4, f); fwrite(reg, 4, 4, f);
    fwrite(G + reg[0], 1, reg[1], f); fwrite(G + reg[2], 1, reg[3], f); fclose(f);
    fprintf(stderr, "[snap] saved %s at flip %llu (%u MB)\n", name, (unsigned long long)g_flips, (reg[1] + reg[3]) >> 20);
}
// Polls the watched range once per frame: logs every change, whatever wrote it (this also catches writes the store hooks cannot see)
static void watch_poll() {
    if (!g_wlen || g_findmode) return;
    static uint8_t prev[1024]; static bool have = false; static int lines = 0;
    uint32_t len = g_wlen > 1024 ? 1024 : g_wlen;
    if (!have) { memcpy(prev, G + g_wlo, len); have = true; return; }
    if (memcmp(prev, G + g_wlo, len) == 0) return;
    if (lines++ >= 20000) return;
    fprintf(stderr, "[poll] flip %llu:", (unsigned long long)g_flips);
    for (uint32_t i = 0; i + 4 <= len; i += 4) { uint32_t a, b; memcpy(&a, prev + i, 4); memcpy(&b, G + g_wlo + i, 4); if (a != b) { float f, o; memcpy(&f, &b, 4); memcpy(&o, &a, 4); fprintf(stderr, " %x:%g>%g", g_wlo + i, o, f); } }
    fprintf(stderr, "\n");
    memcpy(prev, G + g_wlo, len);
}
// F8 toggles a "trace": while on, every frame's changes to the game's globals and heap are appended to logs\trace.bin
static FILE* g_mtrace = nullptr;
static uint32_t g_thi = 0x3F0000;   // end of the traced range: the committed part of the program image (Windows leaves a gap before the stack)
static std::vector<uint8_t> g_hprev;   // previous copy of the guest heap, [GUEST_HEAP_BASE, heap top)
static std::vector<uint8_t> g_iprev;   // previous copy of the program image
static void trace_frame() {
    if (!g_mtrace) return;
    fprof_frame(g_flips);
    const uint32_t lo = 0x10000, hi = g_thi;
    static std::vector<uint32_t> out; out.clear();
    const uint32_t* a = (const uint32_t*)(G + lo); uint32_t* p = (uint32_t*)g_iprev.data(); uint32_t n = (hi - lo) / 4;
    for (uint32_t i = 0; i < n; i++) if (a[i] != p[i]) { out.push_back(lo + i * 4); out.push_back(a[i]); p[i] = a[i]; }
    // the heap, in 4 KB blocks (a block is only looked at word by word when it changed)
    uint32_t htop = guest_heap_top(); if (htop > GUEST_HEAP_MAX) htop = GUEST_HEAP_MAX;
    if (htop - GUEST_HEAP_BASE > g_hprev.size()) g_hprev.resize(htop - GUEST_HEAP_BASE, 0);
    for (uint32_t off = 0; off < htop - GUEST_HEAP_BASE; off += 4096) {
        uint32_t len = htop - GUEST_HEAP_BASE - off; if (len > 4096) len = 4096;
        if (memcmp(G + GUEST_HEAP_BASE + off, g_hprev.data() + off, len) == 0) continue;
        const uint32_t* ha = (const uint32_t*)(G + GUEST_HEAP_BASE + off); uint32_t* hp = (uint32_t*)(g_hprev.data() + off);
        for (uint32_t i = 0; i < len / 4; i++) if (ha[i] != hp[i]) { out.push_back(GUEST_HEAP_BASE + off + i * 4); out.push_back(ha[i]); hp[i] = ha[i]; }
    }
    uint32_t hd[2] = { (uint32_t)g_flips, (uint32_t)(out.size() / 2) };
    static uint64_t bytes = 0; if (bytes > (300ull << 20)) return;
    fwrite(hd, 4, 2, g_mtrace); if (!out.empty()) fwrite(out.data(), 4, out.size(), g_mtrace); bytes += 8 + out.size() * 4;
}
static void trace_toggle() {
    if (g_mtrace) { fclose(g_mtrace); g_mtrace = nullptr; fprof_stop(); fprintf(stderr, "[trace] stopped at flip %llu\n", (unsigned long long)g_flips); return; }
    g_thi = guest_committed_end(0x10000, 0x3F0000);
    fprintf(stderr, "[trace] range 00010000..%08x\n", g_thi);
    g_mtrace = fopen("logs/trace.bin", "wb"); if (!g_mtrace) { fprintf(stderr, "[trace] cannot write logs/trace.bin\n"); return; }
    uint32_t hd[2] = { 0x45525443u, g_thi }; fwrite(hd, 4, 2, g_mtrace);
    fwrite(G + 0x10000, 1, g_thi - 0x10000, g_mtrace);   // full starting image so changes can be replayed
    { uint32_t htop = guest_heap_top(); if (htop > GUEST_HEAP_MAX) htop = GUEST_HEAP_MAX; uint32_t hl = htop - GUEST_HEAP_BASE; fwrite(&hl, 4, 1, g_mtrace); fwrite(G + GUEST_HEAP_BASE, 1, hl, g_mtrace); g_hprev.assign(G + GUEST_HEAP_BASE, G + htop); }
    g_iprev.assign(G + 0x10000, G + g_thi);
    fprintf(stderr, "[trace] started at flip %llu (writing logs/trace.bin; press F8 again to stop)\n", (unsigned long long)g_flips);
    fprof_start();
}
// F7 = find the player: scans the heap for the player's position record (x, y, z, then 1.0 and 0.75) and watches those 12 bytes,
// so the log shows which game functions move the player (and which one pulls him back)
static void find_player() {
    uint32_t top = guest_heap_top(); if (top > GUEST_HEAP_MAX) top = GUEST_HEAP_MAX;
    const uint32_t* h = (const uint32_t*)(G + GUEST_HEAP_BASE); uint32_t n = (top - GUEST_HEAP_BASE) / 4;
    const uint32_t one = 0x3f800000u, q = 0x3f400000u; int found = 0; uint32_t first = 0;
    for (uint32_t i = 0; i + 5 < n; i++) {
        if (h[i + 3] != one || h[i + 4] != q) continue;
        float v[3]; memcpy(v, &h[i], 12);
        bool ok = true; int nz = 0; for (int k = 0; k < 3; k++) { if (!(v[k] > -500.f && v[k] < 500.f)) ok = false; if (v[k] != 0.f) nz++; }
        if (!ok || nz < 2) continue;
        uint32_t ad = GUEST_HEAP_BASE + i * 4; if (found < 12) fprintf(stderr, "[find] candidate %08x: x=%g y=%g z=%g\n", ad, v[0], v[1], v[2]);
        if (!found) first = ad; found++;
    }
    if (!found) { fprintf(stderr, "[find] no player record found (flip %llu)\n", (unsigned long long)g_flips); return; }
    g_wlo = first; g_wlen = 12; g_findmode = true; fprintf(stderr, "[find] %d candidate(s); now watching %08x..+12 from flip %llu\n", found, first, (unsigned long long)g_flips);
}
static void debug_keys() {
    static bool loaded = false; if (!loaded) { loaded = true; load_watch(); }
    { static const bool tt = getenv("NMCII_TRACETEST") != nullptr; if (tt && (g_flips == 600 || g_flips == 900)) trace_toggle(); }
    { static long ta = -1, tb = -1; static bool init = false; if (!init) { init = true; const char* w = getenv("NMCII_TRACEWIN"); if (w) sscanf(w, "%ld-%ld", &ta, &tb); } if (ta >= 0 && ((long)g_flips == ta || (long)g_flips == tb)) trace_toggle(); }   // debugging: NMCII_TRACEWIN=a-b traces flips a..b
    watch_poll(); trace_frame();
    if (display_key_edge(9)) guest_snapshot();
    if (display_key_edge(7)) find_player();
    if (display_key_edge(8)) { fprintf(stderr, "[watch] F8: marker at flip %llu\n", (unsigned long long)g_flips); trace_toggle(); }
}
void game_clock_flip(uint64_t flips, int every);
void game_clock_shift(uint64_t us);
static void audio_pause(bool on);
// Esc or the controller's View button: the game stops here (no sound, its clock and the movie stand still) until the menu is closed
static void pause_for_menu() {
    auto t0 = std::chrono::steady_clock::now();
    audio_pause(true);
    g_gil.unlock();
    menu_run();
    g_flip_waiting = true; g_gil.lock(); g_flip_waiting = false;
    auto d = std::chrono::steady_clock::now() - t0;
    game_clock_shift((uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(d).count());
    movie_shift_time(d);
    audio_pause(false);
}
// ---- hitch log: a frame that takes longer than it should says what it was doing --------------------------------
struct HSamp { uint32_t fn[8]; const char* host[8]; };
static HSamp g_hs[4096]; static std::atomic<uint64_t> g_hs_n{0};
static void hitch_sampler() {     // every millisecond: what is each guest thread doing right now (running guest function X, or inside host call Y)
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        HSamp& h = g_hs[g_hs_n.load(std::memory_order_relaxed) & 4095];
        for (int i = 0; i < 8; i++) { ThreadInfo* t = thread_info_at(i); if (!t) { h.fn[i] = 0; h.host[i] = nullptr; continue; } if (t->inhost) { h.fn[i] = 0; h.host[i] = t->name; } else { h.fn[i] = t->fn; h.host[i] = nullptr; } }
        g_hs_n.fetch_add(1, std::memory_order_release);
    }
}
static void sf_Flip(Cpu& c) {
    using hclk = std::chrono::steady_clock;
    static auto h_last_end = hclk::now(); static const auto h_t0 = h_last_end; static uint64_t h_samp = 0; static unsigned h_ring = 0; static int h_lines = 0;
    static const double h_limit = getenv("NMCII_HITCH_MS") ? atof(getenv("NMCII_HITCH_MS")) : 60.0;
    const auto h_in = hclk::now(); auto h_pres = h_in; double h_gil_ms = 0; bool h_skip = false;
    const uint64_t h_host_ns = t_host_ns, h_slow_ns = t_slow_ns, h_yield_ns = t_yield_ns; const char* const h_slow_name = t_slow_name; const uint32_t h_slow_pr = t_slow_pr;
    Surf* s = surf_of(ARG(0)); g_flips++; g_mathflip = g_flips; debug_keys();
    { static const int every = getenv("NMCII_LOGIC_EVERY") ? atoi(getenv("NMCII_LOGIC_EVERY")) : display_cfg().logic_hz > 0 ? (display_cfg().fps_limit + display_cfg().logic_hz / 2) / display_cfg().logic_hz : 1; game_clock_flip(g_flips, movie_playing() ? 1 : every); }
    if (s && s->back) memcpy(G + s->mem, G + s->back->mem, s->pitch * s->h);
    if (s) {
        if (gpu_render_active()) display_present_gpu(); else
        display_present(G + s->mem, s->pitch, s->w, s->h);
        h_pres = hclk::now();
        if (menu_requested()) { h_skip = true; pause_for_menu(); }
        if (getenv("NMCII_CARDWATCH")) { static uint32_t last[8]; uint32_t v[8] = { rd32(0x104068), rd32(0x117b70), rd32(0x117b68), rd32(0x11a58c), rd32(0x11a590), rd32(0x104064), rd32(0x11a59c + 76), rd32(0x11a59c + 80) };
            if (memcmp(v, last, sizeof v)) { memcpy(last, v, sizeof v); fprintf(stderr, "[cardwatch] curcard=%08x sel=%08x btn=%08x ctrl0=%08x ctrl1=%08x %08x slot0=%08x slot1=%08x\n", v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]); } }
        static auto next = std::chrono::steady_clock::now(); static bool nov = getenv("NMCII_NOVSYNC") != nullptr; static const int env_fps = getenv("NMCII_FPS") ? atoi(getenv("NMCII_FPS")) : 0; const bool mv = movie_playing(); const long frame_us = 1000000L / (env_fps ? env_fps : (mv ? display_cfg().fps_movie : display_cfg().fps_limit)); next += std::chrono::microseconds(nov ? 0 : frame_us);
        auto now = std::chrono::steady_clock::now(); if (next < now) next = now;
        { auto ts = std::chrono::steady_clock::now(); g_gil.unlock(); std::this_thread::sleep_until(next); g_flip_waiting = true; const auto h_tl = hclk::now(); g_gil.lock(); g_flip_waiting = false; h_gil_ms = std::chrono::duration<double, std::milli>(hclk::now() - h_tl).count(); g_perf_sleep_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ts).count(); }
    }
    {   // hitch log
        const auto h_end = hclk::now(); t_flip_done = true; t_yield_ns = 0;
        const double work_ms = std::chrono::duration<double, std::milli>(h_in - h_last_end).count(), pres_ms = std::chrono::duration<double, std::milli>(h_pres - h_in).count();
        const double total = work_ms + pres_ms + h_gil_ms;
        static const bool h_off = getenv("NMCII_NOHITCH") != nullptr;
        if (s && !h_off && !h_skip && g_flips > 120 && total > h_limit && h_lines < 400) {
            h_lines++;
            const uint64_t n_now = g_hs_n.load(std::memory_order_acquire); uint64_t span = n_now - h_samp; if (span > 4000) span = 4000;
            fprintf(stderr, "[hitch] t=%.1fs flip=%llu: %.0f ms (game work %.0f, present %.0f, wait for the big lock %.0f); in host calls %.0f ms, slowest %s %.0f ms from %08x; gave the lock to other threads for %.0f ms; %u guest calls\n",
                    std::chrono::duration<double>(h_in - h_t0).count(), (unsigned long long)g_flips, total, work_ms, pres_ms, h_gil_ms, h_host_ns / 1e6, h_slow_name ? h_slow_name : "-", h_slow_ns / 1e6, h_slow_pr, h_yield_ns / 1e6, t_ringn - h_ring);
            for (int th = 0; th < 8; th++) {
                std::map<uint64_t, int> hist; int any = 0;
                for (uint64_t k = 0; k < span; k++) { const HSamp& h = g_hs[(n_now - 1 - k) & 4095]; uint64_t key = h.host[th] ? (0x8000000000000000ull | (uint64_t)(uintptr_t)h.host[th]) : h.fn[th]; if (key) { hist[key]++; any++; } }
                if (!any) continue;
                std::vector<std::pair<int, uint64_t>> top; for (auto& e : hist) top.push_back({ e.second, e.first }); std::sort(top.begin(), top.end(), [](const std::pair<int, uint64_t>& a, const std::pair<int, uint64_t>& b) { return a.first > b.first; });
                fprintf(stderr, "[hitch]   thread %d (%llu samples):", th, (unsigned long long)span);
                for (size_t i = 0; i < top.size() && i < 3; i++) { if (top[i].first < 3) break; if (top[i].second >> 63) fprintf(stderr, "  in %s x%d", (const char*)(uintptr_t)(top[i].second & 0x7fffffffffffffffull), top[i].first); else fprintf(stderr, "  guest %llx x%d", (unsigned long long)top[i].second, top[i].first); }
                fprintf(stderr, "\n");
            }
            fflush(stderr);
        }
        h_last_end = h_end; h_samp = g_hs_n.load(std::memory_order_acquire); h_ring = t_ringn;
    }
    { static const bool fl = getenv("NMCII_FRAMELOG") != nullptr; if (fl && g_flips % 30 == 0) { fprintf(stderr, "[frame] px written %llu zfail %llu afail %llu\n", (unsigned long long)g_px_ok, (unsigned long long)g_px_z, (unsigned long long)g_px_a); g_px_ok = g_px_z = g_px_a = 0; fprintf(stderr, "[frame] flip %llu draws since last log %llu clears %llu\n", (unsigned long long)g_flips, (unsigned long long)(g_dbg_draws - g_dbg_last), (unsigned long long)g_dbg_clears); g_dbg_last = g_dbg_draws; g_dbg_clears = 0; } }
    if (g_flips == 1 || g_flips % 600 == 0) fprintf(stderr, "[dd] Flip #%llu\n", (unsigned long long)g_flips);
    RET(0);
}

// ---- Direct3D 3 ---------------------------------------------------------------------------------------
static void fill_devdesc(uint32_t d, bool hw) {
    memset(G + d, 0, 252); wr32(d, 252);
    if (!hw) return;                                   // the software description stays empty (flags 0)
    wr32(d + 4, 0x7ff);                                // every field below is filled in
    wr32(d + 8, 2);                                    // D3DCOLOR_RGB
    wr32(d + 12, 0x10 | 0x20 | 0x80 | 0x100 | 0x400 | 0x800);
    wr32(d + 16, 8); wr32(d + 20, 1);                  // transform caps: clipping
    wr32(d + 24, 1);                                   // bClipping
    wr32(d + 28, 16); wr32(d + 32, 1 | 2 | 4); wr32(d + 36, 1); wr32(d + 40, 8);   // lighting caps
    for (uint32_t base : { 44u, 100u }) {              // line caps, triangle caps: everything on
        wr32(d + base, 56);
        for (uint32_t k = 1; k < 12; k++) wr32(d + base + 4 * k, 0xffffffffu);
        wr32(d + base + 48, 32); wr32(d + base + 52, 32);
    }
    wr32(d + 156, 0x400 | 0x800);                      // 16 and 32 bit render targets
    wr32(d + 160, 0x400);                              // 16 bit depth buffers
    wr32(d + 164, 0x10000); wr32(d + 168, 0x10000);
    wr32(d + 172, 1); wr32(d + 176, 1); wr32(d + 180, 1024); wr32(d + 184, 1024);
    wr32(d + 204, 8192); wr32(d + 208, 1024); wr32(d + 212, 1);          // texture repeat, aspect ratio, anisotropy
    wr32(d + 240, 1); wr32(d + 244, 0x1 | 0x2 | 0x4 | 0x8);              // FVF caps (one texture coordinate set), texture ops
    wr16(d + 248, 1); wr16(d + 250, 1);                                  // blend stages, simultaneous textures: the program refuses
                                                                         // to create any texture when the second one is 0
}
static void d3d_EnumDevices(Cpu& c) {
    uint32_t cb = ARG(1), ctx = ARG(2);
    uint32_t guid = gmalloc(16), name = gmalloc(32), desc = gmalloc(64), hal = gmalloc(252), hel = gmalloc(252);
    const uint8_t g[16] = { 0xE0, 0x3D, 0xE6, 0x84, 0xAA, 0x46, 0xCF, 0x11, 0x81, 0x6F, 0x00, 0x00, 0xC0, 0x20, 0x15, 0x6E };   // the "HAL" device
    memcpy(G + guid, g, 16);
    strcpy(gstr(name), "Hardware"); strcpy(gstr(desc), "3D hardware");
    fill_devdesc(hal, true); fill_devdesc(hel, false);
    guest_call(c, cb, guid, desc, name, hal, hel, ctx);
    RET(0);
}

static void d3d_EnumZBufferFormats(Cpu& c) {
    uint32_t cb = ARG(2), ctx = ARG(3);
    uint32_t pf = gmalloc(32); memset(G + pf, 0, 32);
    wr32(pf, 32); wr32(pf + 4, 0x400 /* DDPF_ZBUFFER */); wr32(pf + 12, 16); wr32(pf + 20, 0xffff);   // 16 bit depth buffer
    guest_call(c, cb, pf, ctx);
    RET(0);
}

static uint32_t g_next_handle = 1;
static void d3d_CreateDevice(Cpu& c) { wr32(ARG(3), com_new("IDirect3DDevice3")); fprintf(stderr, "[d3d] device created\n"); RET(0); }
static void d3d_CreateViewport(Cpu& c) { wr32(ARG(1), com_new("IDirect3DViewport3")); RET(0); }
static void d3d_CreateMaterial(Cpu& c) { wr32(ARG(1), com_new("IDirect3DMaterial3")); RET(0); }
static void mat_GetHandle(Cpu& c) { wr32(ARG(2), g_next_handle++); RET(0); }
static void dev_GetCaps(Cpu& c) { fill_devdesc(ARG(1), true); fill_devdesc(ARG(2), false); RET(0); }
static void dev_EnumTextureFormats(Cpu& c) {
    uint32_t cb = ARG(1), ctx = ARG(2);
    struct F { uint32_t flags, bits, r, g, b, a; };
    const F fm[] = { { 0x40, 16, 0xF800, 0x07E0, 0x001F, 0 },                     // RGB 565
                     { 0x40 | 1, 16, 0x7C00, 0x03E0, 0x001F, 0x8000 },             // ARGB 1555
                     { 0x40 | 1, 16, 0x0F00, 0x00F0, 0x000F, 0xF000 } };           // ARGB 4444
    uint32_t pf = gmalloc(32);
    for (const F& f : fm) {
        memset(G + pf, 0, 32); wr32(pf, 32); wr32(pf + 4, f.flags); wr32(pf + 12, f.bits);
        wr32(pf + 16, f.r); wr32(pf + 20, f.g); wr32(pf + 24, f.b); wr32(pf + 28, f.a);
        if (guest_call(c, cb, pf, ctx) == 0) break;      // the callback returns 0 to stop
    }
    gfree(pf); RET(0);
}

// ---- entry points -------------------------------------------------------------------------------------
static void dd_enumerate(Cpu& c) {
    uint32_t cb = ARG(0), ctx = ARG(1);
    uint32_t name = gmalloc(32), desc = gmalloc(32);
    const char* n = "display"; const char* d = "Display";
    for (int k = 0; k < 8; k++) { wr16(name + 2 * k, n[k]); wr16(desc + 2 * k, d[k]); if (!n[k]) break; }
    // callback(GUID* NULL = the primary driver, description, name, context): returns TRUE to go on
    Cpu n2 = c; n2.r[4] = 0; n2.r[5] = desc; n2.r[6] = name; n2.r[7] = ctx; n2.pr = 0; call_guest(n2, cb);
    RET(0);
}
static void dd_create(Cpu& c) {
    uint32_t out = ARG(1);
    wr32(out, com_new("IDirectDraw")); RET(0);
}
static void di_create(Cpu& c) { wr32(ARG(2), com_new(ARG(1) >= 0x500 ? "IDirectInput2W" : "IDirectInputW")); fprintf(stderr, "[input] DirectInputCreate version %x\n", ARG(1)); RET(0); }
static uint32_t g_di_kbd_guid_seen = 0;
static void di_CreateDevice(Cpu& c) {
    uint32_t guid = ARG(1); uint32_t d0 = guid ? rd32(guid) : 0;
    wr32(ARG(2), com_new("IDirectInputDevice2W")); fprintf(stderr, "[input] CreateDevice guid %08x\n", d0); RET(0);
}
// IDirectInput::EnumDevices(type, callback, ref, flags): one keyboard is reported (DIDEVTYPE_KEYBOARD = 3, the game accepts 3 and 4)
static void di_EnumDevices(Cpu& c) {
    uint32_t type = ARG(1), cb = ARG(2), ref = ARG(3);
    fprintf(stderr, "[input] EnumDevices type %u\n", type);
    if (!cb || (type != 0 && type != 3 && type != 4 && type != 1 && type != 2)) { RET(0); return; }
    // the game's Dreamcast pad is a DirectInput JOYSTICK (80-byte DIJOYSTATE); the keyboard class reads 256 bytes. Report both,
    // and the keyboard drives the joystick (see di_GetDeviceState).
    for (int joy = 0; joy < 2; joy++) {
        if (joy == 1) continue;     // the game rejects joystick-class devices (its own table); only the keyboard is reported
        if (joy == 0 && type == 4) continue;
        if (joy == 1 && type == 3) continue;
        uint32_t inst = gmalloc(1200); memset(G + inst, 0, 1200);
        wr32(inst, 1200);
        wr32(inst + 4, joy ? 0x6F1D2B70 : 0x6F1D2B61); wr16(inst + 8, 0xD5A0); wr16(inst + 10, 0x11CF);
        G[inst + 12] = 0xBF; G[inst + 13] = 0xC7; G[inst + 14] = 0x44; G[inst + 15] = 0x45; G[inst + 16] = 0x53; G[inst + 17] = 0x54; G[inst + 18] = 0; G[inst + 19] = 0;
        wr32(inst + 36, joy ? (getenv("NMCII_JOYTYPE") ? (uint32_t)atoi(getenv("NMCII_JOYTYPE")) : 0x0404u) : 0x0103u);                                                  // DIDEVTYPE_JOYSTICK/gamepad : KEYBOARD
        const char* n = joy ? "Controller" : "Keyboard"; for (int k = 0; n[k]; k++) wr16(inst + 40 + 2 * k, n[k]);
        Cpu n2 = c; n2.r[4] = inst; n2.r[5] = ref; n2.pr = 0; call_guest(n2, cb);
    }
    RET(0);
}
static void di_GetDeviceState(Cpu& c) {
    uint32_t cb = ARG(1), buf = ARG(2);
    { static int n = 0; if (n++ < 3 || n % 5000 == 0) fprintf(stderr, "[input] GetDeviceState call #%d size %u\n", n, cb); }
    memset(G + buf, 0, cb);
    if (cb == 256) {
        uint8_t k[256]; input_keys(k); memcpy(G + buf, k, 256);
        // The game turns pad state into logical buttons (obj+0xa68 = logical -> raw map, obj+0xaa0 = raw states). Its keyboard
        // class never fills them, so do it here for the first pad: logical button i is raw button i.
        {
            const uint32_t pad = 0x11a59c;
            const uint32_t lm = pad_logical(k);                       // keyboard and controllers, see pad.cpp
            for (int i = 0; i < 22; i++) {
                G[pad + 0xa68 + i] = (uint8_t)i;
                G[pad + 0xaa0 + i] = ((lm >> i) & 1) ? 0x80 : 0;
            }
        }
        static int shown = 0; if (shown < 20) for (int i = 0; i < 256; i++) if (k[i]) { fprintf(stderr, "[input] key down: dik %02x\n", i); shown++; break; }
    }
    if (cb == 80) {                       // DIJOYSTATE: lX lY lZ lRx lRy lRz slider[2] pov[4] buttons[32]
        uint8_t k[256]; input_keys(k);
        int32_t* a = (int32_t*)(G + buf);
        a[0] = (k[0xCD] ? 1000 : 0) - (k[0xCB] ? 1000 : 0);
        a[1] = (k[0xD0] ? 1000 : 0) - (k[0xC8] ? 1000 : 0);
        for (int i = 0; i < 4; i++) a[8 + i] = -1;
        uint8_t* bt = G + buf + 48;
        static const uint8_t keyfor[10] = {0x2C, 0x2D, 0x2E, 0x2F, 0x1E, 0x1F, 0x20, 0x21, 0x10, 0x11};   // Z X C V A S D F Q W -> buttons 0..9
        for (int i = 0; i < 10; i++) if (k[keyfor[i]]) bt[i] = 0x80;
        if (k[0x1C] || k[0x9C] || k[0x39]) memset(bt, 0x80, 32);                   // Enter / Space: every button (confirm / Start)
        uint32_t mask = 0; for (int i = 0; i < 32; i++) if (bt[i]) mask |= 1u << i;
        static uint32_t lastm = 0; if (mask != lastm) { fprintf(stderr, "[input] pad buttons %08x axes %d %d\n", mask, a[0], a[1]); lastm = mask; }
    }
    RET(0);
}
// buffered keyboard data: DIDEVICEOBJECTDATA {offset, data, time, sequence}, one entry per key change
static void di_GetDeviceData(Cpu& c) {
    uint32_t cb = ARG(1), buf = ARG(2), pn = ARG(3), flags = ARG(4);
    static uint8_t prev[256]; static uint32_t seq = 0; static int calls = 0;
    if (calls++ < 3) fprintf(stderr, "[input] GetDeviceData size %u max %u flags %x\n", cb, pn ? rd32(pn) : 0, flags);
    uint32_t maxn = pn ? rd32(pn) : 0, n = 0;
    uint8_t now[256]; input_keys(now);
    if (buf && cb >= 16)
        for (int i = 0; i < 256 && n < maxn; i++) if (now[i] != prev[i]) {
            wr32(buf + n * cb, i); wr32(buf + n * cb + 4, now[i]); wr32(buf + n * cb + 8, (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); wr32(buf + n * cb + 12, ++seq);
            fprintf(stderr, "[input] key %s: dik %02x\n", now[i] ? "down" : "up", i); prev[i] = now[i]; n++;
        }
    if (pn) wr32(pn, n);
    RET(0);
}
#include "d3d_dev.inc"
static bool gpu_is_target(Surf* s) {
    if (!s || !gpu_render_active()) return false;
    return (g_dev && s == g_dev->rt) || (g_primary && s == g_primary->back);
}
// a rectangle of pixels (a surface, or a movie picture) drawn straight onto the back buffer, no depth, no blending
static void gpu_draw_rect(Surf* src, const uint16_t* m565, int mw, int mh, long ser, float sl, float st, float sr, float sb, float dl, float dt, float dr, float db) {
    GpuState gs; memset(&gs, 0, sizeof gs);
    gs.colorwrite = true; gs.zfunc = 8; gs.srcblend = 2; gs.dstblend = 1; gs.afunc = 8; gs.cull = 1; gs.tfactor = 0xffffffffu;
    gs.colorop = 4; gs.colorarg1 = 2; gs.colorarg2 = 1; gs.alphaop = 2; gs.alphaarg1 = 2; gs.alphaarg2 = 1; gs.addr = 3;
    GpuTexSrc ts; float tw, th;
    if (m565) { ts.movie = true; ts.pix565 = m565; ts.w = mw; ts.h = mh; ts.serial = ser; tw = (float)mw; th = (float)mh; ts.key = (const char*)src + 1; }
    else { ts.key = src; ts.mem = G + src->mem; ts.w = (int)src->w; ts.h = (int)src->h; ts.pitch = (int)src->pitch; memcpy(ts.pf, src->pf, sizeof ts.pf); tw = (float)src->w; th = (float)src->h; }
    float u0 = sl / tw, v0 = st / th, u1 = sr / tw, v1 = sb / th;
    GpuVert q[4] = { { dl, dt, 1.f, u0, v0, 0xffffffffu }, { dr, dt, 1.f, u1, v0, 0xffffffffu }, { dr, db, 1.f, u1, v1, 0xffffffffu }, { dl, db, 1.f, u0, v1, 0xffffffffu } };
    int W = g_dev && g_dev->rt ? (int)g_dev->rt->w : 640, H = g_dev && g_dev->rt ? (int)g_dev->rt->h : 480;
    GpuVert t1[3] = { q[0], q[1], q[3] }, t2[3] = { q[1], q[2], q[3] };
    gpu_tri(gs, &ts, t1, 0, 0, W, H); gpu_tri(gs, &ts, t2, 0, 0, W, H);
}

// DirectSound: buffers keep their sample memory in the guest heap. Nothing is played yet, but the play cursor moves
// in real time and the buffer's notification events fire when it passes their offsets, because the program's
// streaming threads wait on those events to refill the buffer.
struct SndNotify { uint32_t offset, event; };
struct SndBuf {
    uint32_t mem = 0, size = 0; bool playing = false, looping = false;
    double pos = 0; double rate = 44100.0 * 4;   // bytes per second
    uint32_t freq = 44100, wfmt[4] = { 1, 2, 44100, 176400 };   // sample rate in Hz as the game sees it; format tag, channels, rate, bytes/s
    std::vector<SndNotify> notes;
    std::chrono::steady_clock::time_point last;
    int ch = 2, bits = 16, vol = 0, pan = 0, tag = 1; float gl = 1.f, gr = 1.f; std::vector<int16_t> pcm;   // pcm: decoded copy of an ADPCM buffer
    std::vector<uint8_t> fresh; bool stream = false; unsigned locks = 0, silent = 0;   // fresh: 256 byte chunks the game has written since they were last played (streaming buffers pause instead of replaying old data)   // sample layout and volume/pan gains
    double mixcarry = 0;
};
static std::vector<SndBuf*> g_sndbufs;
void os_signal_event(uint32_t h);                // os.cpp

// ---- audio output: every playing buffer is mixed to 44.1 kHz stereo 16 bit and sent to the sound card through SDL2.dll (queue mode).
// NMCII_WAVOUT=<file> also writes the raw mix to a file (sandbox testing; raw s16le stereo 44100).
static const int OUT_RATE = 44100;
#ifdef _WIN32
extern "C" { __declspec(dllimport) void* __stdcall LoadLibraryA(const char*); __declspec(dllimport) void* __stdcall GetProcAddress(void*, const char*); }   // com.cpp does not include windows.h
static struct SdlAudio {
    int (*InitSub)(uint32_t) = nullptr; uint32_t (*Open)(const char*, int, const void*, void*, int) = nullptr; void (*Pause)(uint32_t, int) = nullptr;
    int (*Queue)(uint32_t, const void*, uint32_t) = nullptr; uint32_t (*Queued)(uint32_t) = nullptr; void (*Clear)(uint32_t) = nullptr; uint32_t dev = 0; bool tried = false;
} g_sa;
#endif
static std::atomic<bool> g_audio_paused{false};   // the pause menu is open: nothing is mixed and the sound card queue is emptied
static void audio_pause(bool on) {
    g_audio_paused = on;
#ifdef _WIN32
    if (on && g_sa.dev && g_sa.Clear) g_sa.Clear(g_sa.dev);
#endif
}
static void audio_out(const int16_t* s, int frames) {
    if (const char* w = getenv("NMCII_WAVOUT")) { static FILE* f = fopen(w, "wb"); if (f) { fwrite(s, 4, frames, f); fflush(f); } }
#ifdef _WIN32
    if (!g_sa.tried) {
        g_sa.tried = true;
        void* h = LoadLibraryA("SDL2.dll");
        if (h) {
            *(void**)&g_sa.InitSub = (void*)GetProcAddress(h, "SDL_InitSubSystem"); *(void**)&g_sa.Open = (void*)GetProcAddress(h, "SDL_OpenAudioDevice");
            *(void**)&g_sa.Pause = (void*)GetProcAddress(h, "SDL_PauseAudioDevice"); *(void**)&g_sa.Queue = (void*)GetProcAddress(h, "SDL_QueueAudio"); *(void**)&g_sa.Queued = (void*)GetProcAddress(h, "SDL_GetQueuedAudioSize"); *(void**)&g_sa.Clear = (void*)GetProcAddress(h, "SDL_ClearQueuedAudio");
            if (g_sa.InitSub && g_sa.Open && g_sa.Pause && g_sa.Queue && g_sa.Queued && g_sa.InitSub(0x10) == 0) {
                uint8_t want[32] = {0}, have[32] = {0};
                *(int*)(want + 0) = OUT_RATE; *(uint16_t*)(want + 4) = 0x8010; want[6] = 2; *(uint16_t*)(want + 8) = 1024;   // SDL_AudioSpec: freq, format S16, channels, samples
                g_sa.dev = g_sa.Open(nullptr, 0, want, have, 0);
                if (g_sa.dev) { g_sa.Pause(g_sa.dev, 0); fprintf(stderr, "[audio] sound card opened: %d Hz, %d channels\n", *(int*)have, have[6]); }
                else fprintf(stderr, "[audio] SDL could not open the sound card\n");
            } else fprintf(stderr, "[audio] SDL2.dll audio not available: no sound\n");
        } else fprintf(stderr, "[audio] SDL2.dll not found: no sound\n");
    }
    if (g_sa.dev) {
        // The game lets this thread run about once per frame (55 ms at 18 fps), so audio arrives in bursts of exactly the elapsed time.
        // Keep a 100 ms cushion in the sound card queue, otherwise it runs dry between bursts and the sound stutters and drags.
        if (g_sa.Queued(g_sa.dev) == 0) { static std::vector<int16_t> pad((size_t)(OUT_RATE / 10) * 2, 0); g_sa.Queue(g_sa.dev, pad.data(), (uint32_t)pad.size() * 2); }
        if (g_sa.Queued(g_sa.dev) < (uint32_t)(OUT_RATE * 4 * 0.4)) g_sa.Queue(g_sa.dev, s, (uint32_t)frames * 4);   // drop instead of letting the lag grow
    }   // drop instead of letting the lag grow
#endif
}

// Dreamcast sound chip ADPCM (wave format tag 0x20, 4 bit, low nibble first): decode a whole buffer to 16 bit samples
static void adpcm_decode(SndBuf* b) {
    static const int diff[16] = { 1, 3, 5, 7, 9, 11, 13, 15, -1, -3, -5, -7, -9, -11, -13, -15 };
    static const int scale[16] = { 230, 230, 230, 230, 307, 409, 512, 614, 230, 230, 230, 230, 307, 409, 512, 614 };
    b->pcm.resize((size_t)b->size * 2); int pred = 0, step = 127;
    for (uint32_t i = 0; i < b->size; i++) {
        uint8_t v = G[b->mem + i];
        for (int h = 0; h < 2; h++) {
            int n = h ? (v >> 4) : (v & 15);
            pred += step * diff[n] / 8; pred = pred > 32767 ? 32767 : (pred < -32768 ? -32768 : pred);
            step = (step * scale[n]) >> 8; step = step < 127 ? 127 : (step > 24576 ? 24576 : step);
            b->pcm[(size_t)i * 2 + h] = (int16_t)pred;
        }
    }
}
// add `frames` output frames of buffer b (read from byte position `start`) into acc (interleaved stereo float)
static void snd_mix(SndBuf* b, double start, int frames, std::vector<float>& acc) {
    if (!b->mem || !b->size) return;
    { static long only = getenv("NMCII_MIXONLY") ? atol(getenv("NMCII_MIXONLY")) : 0; if (only && (long)b->size != only) return; }
    if (b->tag == 0x20) {   // ADPCM: two samples per byte, mono
        if (b->pcm.empty()) return;
        double step = b->rate / OUT_RATE, p = start; size_t ns = b->pcm.size();
        for (int j = 0; j < frames; j++, p += step) {
            if (p >= b->size) { if (b->looping) p = fmod(p, (double)b->size); else break; }
            size_t si = (size_t)(p * 2); if (si >= ns) si = ns - 1; float v = b->pcm[si] / 32768.f;
            acc[2 * j] += v * b->gl; acc[2 * j + 1] += v * b->gr;
        }
        return;
    }
    if (b->bits < 8) return;
    bool strm = b->stream && b->looping && !b->fresh.empty();   // streaming buffer: chunks the game has not rewritten since they were played are silence, not a replay
    int fb = b->ch * (b->bits / 8); if (fb <= 0) return;
    double step = b->rate / OUT_RATE, p = start; uint32_t nfr = b->size / fb; if (!nfr) return;
    for (int j = 0; j < frames; j++, p += step) {
        if (p >= b->size) { if (b->looping) p = fmod(p, (double)b->size); else break; }
        if (strm) { size_t ck = (size_t)(p / 256); if (ck < b->fresh.size() && !b->fresh[ck]) { b->silent++; continue; } }
        uint32_t fi = (uint32_t)(p / fb); if (fi >= nfr) fi = nfr - 1;
        const uint8_t* s = G + b->mem + (size_t)fi * fb; float l, r;
        if (b->bits == 16) { l = (int16_t)(s[0] | (s[1] << 8)) / 32768.f; r = b->ch > 1 ? (int16_t)(s[2] | (s[3] << 8)) / 32768.f : l; }
        else { l = ((int)s[0] - 128) / 128.f; r = b->ch > 1 ? ((int)s[1] - 128) / 128.f : l; }
        acc[2 * j] += l * b->gl; acc[2 * j + 1] += r * b->gr;
    }
    if (strm) {   // chunks fully passed are used up
        double endp = p; if (endp >= b->size) endp = fmod(endp, (double)b->size);
        size_t c0 = (size_t)(start / 256), c1 = (size_t)(endp / 256), n = b->fresh.size() - 2;
        for (size_t k = c0; k != c1 && n; k = (k + 1) % n) b->fresh[k] = 0;
    }
}
static double mus_ms() { static auto t0 = std::chrono::steady_clock::now(); return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); }
static std::atomic<uint64_t> g_mus_w{0}, g_mus_p{0};   // music stream: bytes the game has written / bytes the mixer has played (diagnostics)
static void snd_tick() {
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        std::lock_guard<FairLock> lk(g_gil);
        auto now = std::chrono::steady_clock::now();
        if (g_audio_paused.load()) { for (SndBuf* b : g_sndbufs) b->last = now; continue; }
        static std::vector<float> acc; int maxn = 0; static std::vector<std::pair<SndBuf*, std::pair<double, int>>> todo; todo.clear();
        for (SndBuf* b : g_sndbufs) {
            if (!b->playing || !b->size) continue;
            double dt = std::chrono::duration<double>(now - b->last).count(); b->last = now;
            double old = b->pos, np = old + dt * b->rate;
            b->mixcarry += dt * OUT_RATE; int nfr = (int)b->mixcarry; b->mixcarry -= nfr; if (nfr > OUT_RATE / 4) nfr = OUT_RATE / 4;
            if (nfr > 0) { todo.push_back({ b, { old, nfr } }); if (nfr > maxn) maxn = nfr; }
            bool wrapped = false;
            if (np >= b->size) { if (b->looping) { np = fmod(np, (double)b->size); wrapped = true; } else { np = b->size; b->playing = false; } }
            for (auto& n : b->notes) {
                if (n.offset == 0xffffffffu) { if (!b->playing) os_signal_event(n.event); continue; }
                bool hit = wrapped ? (n.offset > old || n.offset <= np) : (n.offset > old && n.offset <= np);
                if (old == 0 && np > 0 && n.offset == 0) hit = true;
                if (hit) os_signal_event(n.event);
            }
            if (b->size == 65536) g_mus_p += (uint64_t)((wrapped ? np + b->size : np) - old);
            b->pos = np;
        }
        { static auto lastrep = std::chrono::steady_clock::now(); if (std::chrono::duration<double>(now - lastrep).count() > 5.0) { lastrep = now; for (SndBuf* b : g_sndbufs) if (b->stream && b->playing) fprintf(stderr, "[audio] stream buffer %u bytes: pos=%.0f locks=%u silent frames=%u\n", b->size, b->pos, b->locks, b->silent); } }
        if (maxn > 0) {
            acc.assign((size_t)maxn * 2, 0.f);
            for (auto& t : todo) snd_mix(t.first, t.second.first, t.second.second, acc);
            static std::vector<int16_t> o; o.resize((size_t)maxn * 2);
            for (size_t i = 0; i < o.size(); i++) { float v = acc[i]; { float a = v < 0 ? -v : v; if (a > 0.8f) { a = 0.8f + 0.2f * tanhf((a - 0.8f) / 0.2f); v = v < 0 ? -a : a; } } v = v > 1.f ? 1.f : (v < -1.f ? -1.f : v); o[i] = (int16_t)(v * 32767.f); }
            audio_out(o.data(), maxn);
        }
    }
}

// Freeze watchdog: if the game stops presenting frames for 3 seconds, say what it was doing last
static void watchdog() {
    uint64_t last = g_flips; int stuck = 0;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        if (g_flips != last) { last = g_flips; stuck = 0; continue; }
        ++stuck;
        if (stuck == 3 && g_cur_name && !strstr(g_cur_name, "Flip")) { static bool once = false; if (!once) { once = true; fprintf(stderr, "[watchdog] the game is spinning without presenting a frame: saving a snapshot of its memory\n"); guest_snapshot(); } }   // a hang inside the game's own code (not just a pause or the menu)
        if (stuck == 3 || stuck % 15 == 0) {
            fprintf(stderr, "[watchdog] no frame for %d s at flip %llu, last host function: %s called from %08x, last guest function entered %08x\n", stuck, (unsigned long long)g_flips, g_cur_name ? g_cur_name : "?", g_last_pr, g_last_fn);
            if (const char* dm = getenv("NMCII_DUMPMEM")) { unsigned a = 0, n = 0; char path[256] = {0}; if (sscanf(dm, "%x:%x:%255s", &a, &n, path) == 3) { FILE* f = fopen(path, "wb"); if (f) { fwrite(G + a, 1, n, f); fclose(f); fprintf(stderr, "[dump] wrote %u bytes from %08x to %s\n", n, a, path); } } }
            if (const char* pk = getenv("NMCII_PEEK")) { std::string s = pk; size_t p = 0; while (p < s.size()) { size_t q = s.find(',', p); if (q == std::string::npos) q = s.size(); uint32_t a = (uint32_t)strtoul(s.substr(p, q - p).c_str(), nullptr, 16); p = q + 1;
                fprintf(stderr, "[peek] %08x:", a); for (int i = 0; i < 32; i++) fprintf(stderr, " %08x", rd32(a + 4 * i)); fprintf(stderr, "\n"); } }
            for (ThreadInfo* t : g_threads) if (t->ring && t->id == 0) { fprintf(stderr, "[watchdog]   thread 0 recent calls:"); for (unsigned i = 0; i < 256; i++) fprintf(stderr, " %x", t->ring[(*t->ringn + i) & 255]); fprintf(stderr, "\n"); }
            for (ThreadInfo* t : g_threads) fprintf(stderr, "[watchdog]   thread %d: last host call %s from %08x, last guest function %08x, %llu host calls\n", t->id, t->name, t->pr, t->fn, (unsigned long long)t->calls);
            for (size_t i = 0; i < g_sndbufs.size(); i++) { SndBuf* b = g_sndbufs[i]; if (b->playing || !b->notes.empty()) fprintf(stderr, "[watchdog]   sound %zu: playing=%d looping=%d pos=%.0f size=%u notes=%zu\n", i, (int)b->playing, (int)b->looping, b->pos, b->size, b->notes.size()); }
        }
    }
}
static void ds_create(Cpu& c) { wr32(ARG(1), com_new("IDirectSound")); fprintf(stderr, "[sound] DirectSoundCreate\n"); RET(0); }
static void ds_CreateSoundBuffer(Cpu& c) {
    uint32_t d = ARG(1), size = rd32(d + 8), wf = rd32(d + 16);
    SndBuf* b = new SndBuf; b->size = size;
    if (size >= 4096) b->fresh.assign(size / 256 + 2, 0);
    if (size) { b->mem = gmalloc(size + 64); memset(G + b->mem, 0, size + 64); }   // 64 spare bytes: the game's clear loop needs at least 16 bytes per lock
    if (wf) { b->rate = (double)rd32(wf + 8); b->freq = rd32(wf + 4); b->ch = rd16(wf + 2); b->bits = rd16(wf + 14); b->tag = rd16(wf); if (b->tag == 0x20) b->rate = b->freq / 2.0; if (b->ch < 1 || b->ch > 2) b->ch = 2; if (b->bits != 8 && b->bits != 16) b->bits = 16; }
    fprintf(stderr, "[sound] CreateSoundBuffer flags=%x bytes=%u rate=%.0f tag=%u ch=%d bits=%d hz=%u block=%u\n", rd32(d + 4), size, b->rate, wf ? (unsigned)rd16(wf) : 0u, b->ch, b->bits, b->freq, wf ? (unsigned)rd16(wf + 12) : 0u);
    g_sndbufs.push_back(b);
    wr32(ARG(2), com_new("IDirectSoundBuffer", b)); RET(0);
}
static SndBuf* snd_of(Cpu& c) { auto it = g_objs.find(ARG(0)); return it == g_objs.end() ? nullptr : (SndBuf*)it->second.data; }
static void dsb_Lock(Cpu& c) {
    SndBuf* b = snd_of(c); if (!b) { RET(0x80004005); return; }
    uint32_t off = ARG(1), n = ARG(2); if (off > b->size) off = 0; if (n > b->size - off) n = b->size - off;
    // the game's buffer-clear loop (f_000bb858) assumes at least 4 words per call; tiny locks would loop 4G times
    b->locks++;
    if (!b->fresh.empty() && n) for (uint32_t k = off / 256; k <= (off + n - 1) / 256 && k < b->fresh.size(); k++) b->fresh[k] = 1;
    if (n && n < 16) n = 16;   // never hand back less than asked for: the stream filler loops until its bytes are written
    { static int ll = 0; if (ll++ < 40) fprintf(stderr, "[sound] Lock off=%u asked=%u gave=%u of %u\n", ARG(1), ARG(2), n, b->size); }
    wr32(ARG(3), b->mem + off); wr32(STACKARG(0), n);
    if (STACKARG(1)) wr32(STACKARG(1), 0); if (STACKARG(2)) wr32(STACKARG(2), 0);
    RET(0);
}
static void dsb_GetCurrentPosition(Cpu& c) {
    SndBuf* b = snd_of(c); if (b && b->size == 65536) { static int gn = 0; if (gn++ < 3000) fprintf(stderr, "[music] %.0fms flip %llu GetPos pos=%.0f\n", mus_ms(), (unsigned long long)g_flips, b->pos); } uint32_t p = b ? (uint32_t)b->pos : 0;
    if (ARG(1)) wr32(ARG(1), p); if (ARG(2)) wr32(ARG(2), b && b->size ? (p + 1024) % b->size : 0); RET(0);
}
// the game copies the format out of the buffer and later divides by its fields (channels): zeros there made it divide by zero and never refill
static void dsb_GetFormat(Cpu& c) {
    SndBuf* b = snd_of(c); uint32_t wf = ARG(1);
    if (b && wf) {
        uint32_t ch = b->ch ? b->ch : 2, bits = b->bits ? b->bits : 16, blk = (ch * bits) / 8; if (!blk) blk = 1;
        wr16(wf, b->tag ? b->tag : 1); wr16(wf + 2, ch); wr32(wf + 4, b->freq ? b->freq : 44100);
        wr32(wf + 8, (b->tag == 0x20) ? (uint32_t)(b->freq ? b->freq : 22050) : (b->freq ? b->freq : 44100) * blk);
        wr16(wf + 12, blk); wr16(wf + 14, bits); if (ARG(2) >= 18) wr16(wf + 16, 0);
        if (ARG(3)) wr32(ARG(3), 18);
    }
    RET(0);
}
static void dsb_GetCaps(Cpu& c) {   // DSBCAPS: size, flags, buffer bytes, unlock transfer rate, cpu overhead
    SndBuf* b = snd_of(c); uint32_t p = ARG(1);
    if (b && p) { wr32(p, 20); wr32(p + 4, 0x8 | 0x2); wr32(p + 8, b->size); wr32(p + 12, 0); wr32(p + 16, 0); }
    RET(0);
}
static void dsb_GetStatus(Cpu& c) { SndBuf* b = snd_of(c); wr32(ARG(1), b && b->playing ? (1 | (b->looping ? 4 : 0)) : 0); RET(0); }
static void dsb_Play(Cpu& c) {
    SndBuf* b = snd_of(c); if (!b) { RET(0); return; }
    static bool started = false; if (!started) { started = true; std::thread(snd_tick).detach(); std::thread(watchdog).detach(); if (!getenv("NMCII_NOHITCH")) std::thread(hitch_sampler).detach(); }
    if (b->tag == 0x20 && b->mem) adpcm_decode(b);
    bool loopf = (ARG(3) & 1) != 0;   // Play(res1,res2,flags): only flags matter (stack args are garbage)
    b->stream = false;   // silence-for-stale-chunks muted the music (the game fills it once); replay instead
    if (!loopf && b->pos >= b->size) b->pos = 0;   // a finished one-shot rewinds, as on real DirectSound
    b->playing = true; b->looping = loopf; b->last = std::chrono::steady_clock::now();
    { static int pn = 0; if (pn++ < 400) fprintf(stderr, "[sound] Play size=%u tag=%u looping=%d flags=%x pos=%.0f\n", b->size, b->tag, (int)b->looping, ARG(3), b->pos); } RET(0);
}
// the game reads these back and divides by them, so they must report real values (zero made its sound code loop forever)
static void dsb_GetFrequency(Cpu& c) { SndBuf* b = snd_of(c); if (ARG(1)) wr32(ARG(1), b ? b->freq : 44100); RET(0); }
static void dsb_SetFrequency(Cpu& c) { SndBuf* b = snd_of(c); if (b && ARG(1) && b->freq) { double f = (ARG(1) == 0) ? 1.0 : (double)ARG(1) / b->freq; b->rate *= f; b->freq = ARG(1); } RET(0); }
static void dsb_GetVolume(Cpu& c) { if (ARG(1)) wr32(ARG(1), 0); RET(0); }
static void dsb_GetPan(Cpu& c) { if (ARG(1)) wr32(ARG(1), 0); RET(0); }
static void dsb_Stop(Cpu& c) { SndBuf* b = snd_of(c); if (b) b->playing = false; static int n = 0; if (b && n++ < 200) fprintf(stderr, "[sound] Stop pr=%08x size=%u after %.0f ms pos=%.0f\n", c.pr, b->size, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - b->last).count(), b->pos); RET(0); }
static void dsb_SetCurrentPosition(Cpu& c) { SndBuf* b = snd_of(c); if (b) b->pos = ARG(1); static int n = 0; if (b && n++ < 200) fprintf(stderr, "[sound] SetPos size=%u pos=%u\n", b->size, ARG(1)); RET(0); }

static void snd_gain(SndBuf* b, int vol, int pan) {   // DirectSound: volume and pan in 1/100 dB
    double v = vol <= -10000 ? 0.0 : pow(10.0, vol / 2000.0), l = 1.0, r = 1.0;
    if (pan > 0) l = pan >= 10000 ? 0.0 : pow(10.0, -pan / 2000.0); else if (pan < 0) r = pan <= -10000 ? 0.0 : pow(10.0, pan / 2000.0);
    b->gl = (float)(v * l); b->gr = (float)(v * r);
}
static void dsb_Unlock(Cpu& c) {   // testing aid: NMCII_STREAMDUMP=<file> appends everything the game writes into streaming buffers
    static FILE* f = getenv("NMCII_STREAMDUMP") ? fopen(getenv("NMCII_STREAMDUMP"), "wb") : nullptr;
    SndBuf* b = snd_of(c);
    static long dumped = 0; if (f && b && dumped < 24000000 && b->size >= 17664 && ARG(1) && ARG(2) && ARG(2) <= 65536) { uint32_t hdr[3] = { ARG(2), (uint32_t)(ARG(1) - b->mem), b->size }; fwrite(hdr, 4, 3, f); fwrite(G + ARG(1), 1, ARG(2), f); dumped += ARG(2); fflush(f); }
    if (b && b->size == 65536 && ARG(1) && ARG(2)) {   // diagnostics: is the music buffer getting real audio?
        if (ARG(2) > 16) g_mus_w += ARG(2);
        static int un = 0; if (un++ < 3000) { int pk = 0; int16_t* s = (int16_t*)(G + ARG(1)); for (uint32_t i = 0; i < ARG(2) / 2; i++) pk = std::max(pk, (int)abs(s[i])); fprintf(stderr, "[music] %.0fms flip %llu Unlock off=%u n=%u peak=%d cursor=%.0f playing=%d pr=%08x\n", mus_ms(), (unsigned long long)g_flips, (uint32_t)(ARG(1) - b->mem), ARG(2), pk, b->pos, (int)b->playing, c.pr); }
    }
    RET(0);
}
static void dsb_SetVolume(Cpu& c) { SndBuf* b = snd_of(c); if (b) { b->vol = (int)ARG(1); snd_gain(b, b->vol, b->pan); } RET(0); }
static void dsb_SetPan(Cpu& c) { SndBuf* b = snd_of(c); if (b) { b->pan = (int)ARG(1); snd_gain(b, b->vol, b->pan); } RET(0); }
static void ds_Duplicate(Cpu& c) {   // IDirectSound::DuplicateSoundBuffer(this, source, &out): a second buffer over the same samples
    auto it = g_objs.find(ARG(1)); SndBuf* s = it == g_objs.end() ? nullptr : (SndBuf*)it->second.data;
    if (!s) { RET(0x80004005); return; }
    SndBuf* b = new SndBuf(*s); b->playing = false; b->pos = 0; b->notes.clear(); b->mixcarry = 0; b->vol = 0; b->pan = 0; b->gl = b->gr = 1.f;
    g_sndbufs.push_back(b); wr32(ARG(2), com_new("IDirectSoundBuffer", b)); RET(0);
}
static void dsb_SetFormat(Cpu& c) { SndBuf* b = snd_of(c); if (b && ARG(1)) { b->rate = (double)rd32(ARG(1) + 8); b->freq = rd32(ARG(1) + 4); b->ch = rd16(ARG(1) + 2); b->bits = rd16(ARG(1) + 14); if (b->ch < 1 || b->ch > 2) b->ch = 2; if (b->bits != 8 && b->bits != 16) b->bits = 16; } RET(0); }
static void dsn_SetNotificationPositions(Cpu& c) {
    SndBuf* b = snd_of(c); if (!b) { RET(0); return; }
    b->notes.clear();
    for (uint32_t i = 0; i < ARG(1); i++) b->notes.push_back({ rd32(ARG(2) + 8 * i), rd32(ARG(2) + 8 * i + 4) });
    fprintf(stderr, "[sound] %u notification positions\n", ARG(1)); RET(0);
}
static void unimpl_entry(Cpu& c) {
    fprintf(stderr, "\nUNIMPLEMENTED OS FUNCTION: %s (args %08x %08x %08x %08x)\n", g_cur_name, c.r[4], c.r[5], c.r[6], c.r[7]);
    exit(3);
}


// ---- Maple devices: the memory cards ------------------------------------------------------------------------------
// The game finds storage devices with MapleEnumerateDevices, makes each with MapleCreateDevice and asks the device for its flash interface.
// Each card is an image file in save\ (MemoryCard01.vmu, MemoryCard02.vmu) next to the project's other folders.
static const int MAPLE_CARDS = 2;
static Vmu* g_cards[MAPLE_CARDS];
static Vmu* maple_card(int i) {
    if (i < 0 || i >= MAPLE_CARDS) return nullptr;
    if (!g_cards[i]) {
        char p[64]; snprintf(p, sizeof p, "save/MemoryCard%02d.vmu", i + 1);
        g_cards[i] = new Vmu; g_cards[i]->open(p);
        fprintf(stderr, "[maple] memory card %d: %s (%d free blocks)\n", i + 1, p, g_cards[i]->free_blocks());
    }
    return g_cards[i];
}
static const uint32_t MAPLE_GUID_TAG = 0x4d504c45;          // our device ids: {tag, function, port, slot}
static void maple_enumerate(Cpu& c) {
    uint32_t fn = ARG(0), cb = ARG(1), ctx = ARG(2);
    fprintf(stderr, "[maple] enumerate function %x callback %08x\n", fn, cb);
    if (fn != 2 || getenv("NMCII_NOCARD")) { RET(0); return; }   // only the storage function (memory cards) is reported
    for (int port = 0; port < MAPLE_CARDS; port++) {
        uint32_t inst = gmalloc(128); memset(G + inst, 0, 128);
        wr32(inst, MAPLE_GUID_TAG); wr32(inst + 4, fn); wr32(inst + 8, (uint32_t)port); wr32(inst + 12, 1);
        wr32(inst + 16, fn); wr32(inst + 20, (uint32_t)port); wr32(inst + 24, 1);
        maple_card(port);
        uint32_t r = guest_call(c, cb, inst, ctx);
        gfree(inst);
        if (!r) break;
    }
    // The game only uses a card once something has made it the "current card" (index = port | slot << 2); on the console that happens
    // from its own controller screen. With a card sitting in the first slot of the first controller we select it right away.
    if (fn == 2 && !getenv("NMCII_NOCURCARD")) {
        uint32_t ctrl = rd32(0x11a58c);
        if (rd32(0x104068) == 0xffffffffu && ctrl && rd32(ctrl + 76)) { wr32(0x104068, 0); fprintf(stderr, "[maple] memory card in the first slot selected as the current card\n"); }
    }
    RET(0);
}
static void maple_create(Cpu& c) {
    uint32_t g = ARG(0), out = ARG(1);
    uint32_t tag = rd32(g), fn = rd32(g + 4), port = rd32(g + 8);
    fprintf(stderr, "[maple] MapleCreateDevice tag %08x function %x port %u\n", tag, fn, port);
    if (tag != MAPLE_GUID_TAG || fn != 2 || port >= (uint32_t)MAPLE_CARDS) { if (out) wr32(out, 0); RET(0x80004005u); return; }
    wr32(out, com_new("IMapleDevice", (void*)(uintptr_t)(port + 1))); RET(0);
}
// ---- the card API as the game uses it (worked out from the game's own calls; every call is logged as [maple]) ----------
// IMapleFlash (the card):  slot 5 GetDeviceInfo(this, info*)      slot 6/7 EnumFiles(this, callback, ctx)
//                          slot 8 CreateFile(this, IMapleFile** out, desc*)   slot 10 OpenFile(this, IMapleFile** out, name)   slot 11 IsReady(this)
// IMapleFile (one file):   slot 4 Read(this, offset, size, buf)   slot 5 Write(this, offset, size, buf)   slot 6 Delete(this)   slot 2 Release
// A file on the card is the game's descriptor blob (names, icon and so on) followed by its data, kept in the .vmu image as one file.
struct MapleFile { int card; char name[13]; };
static const uint32_t MAPLE_E_FAIL = 0x80004005u;
static int maple_port_of(uint32_t obj) { auto it = g_objs.find(obj); return it == g_objs.end() ? -1 : (int)(uintptr_t)it->second.data - 1; }
static std::string maple_name(uint32_t p) { char n[13] = {}; for (int i = 0; i < 12 && p; i++) { char ch = (char)G[p + i]; if (!ch) break; n[i] = ch; } return n; }
static uint32_t mv_hdr(Vmu* v, int idx) { const uint8_t* e = v->entry(idx); return e[28] | (e[29] << 8) | (e[30] << 16) | ((uint32_t)e[31] << 24); }
static uint32_t mv_cap(Vmu* v, int idx) { const uint8_t* e = v->entry(idx); return (uint32_t)(e[24] | (e[25] << 8)) * 512u; }
static int mv_make(Vmu* v, const std::string& name, uint32_t bytes, uint32_t hdr) {
    int idx = v->create(name.c_str(), (int)((bytes + 511) / 512), 0x33, 0);
    if (idx >= 0) { uint8_t* e = v->entry(idx); e[28] = (uint8_t)hdr; e[29] = (uint8_t)(hdr >> 8); e[30] = (uint8_t)(hdr >> 16); e[31] = (uint8_t)(hdr >> 24); }
    return idx;
}
static uint32_t maple_new_file(int card, const std::string& name) {
    MapleFile* f = new MapleFile; f->card = card; memset(f->name, 0, sizeof f->name); strncpy(f->name, name.c_str(), 12);
    return com_new("IMapleFile", f);
}
static void maple_flash_slot(Cpu& c, int slot) {
    uint32_t th = ARG(0), a1 = ARG(1), a2 = ARG(2), a3 = ARG(3);
    int port = maple_port_of(th); Vmu* v = port >= 0 ? maple_card(port) : nullptr;
    if (slot == 11) { RET(v ? 0 : MAPLE_E_FAIL); return; }          // ready check (called before every operation)
    fprintf(stderr, "[maple] card%d Flash::slot%d a1=%08x a2=%08x a3=%08x\n", port + 1, slot, a1, a2, a3);
    if (!v) { RET(MAPLE_E_FAIL); return; }
    switch (slot) {
    case 5: {   // GetDeviceInfo(info*): the game puts its buffer size in the first words, we report the card's size and free space
        fprintf(stderr, "[maple]   device info in:"); for (int i = 0; i < 8; i++) fprintf(stderr, " %x", rd32(a1 + 4 * i)); fprintf(stderr, "\n");
        wr32(a1 + 8, 200); wr32(a1 + 12, 512); wr32(a1 + 16, 200); wr32(a1 + 20, (uint32_t)v->free_blocks());
        RET(0); return; }
    case 6: case 7: {   // EnumFiles(callback, ctx): callback(this, value, info*, ctx) for every file, stops when it returns 0
        auto files = v->list(); fprintf(stderr, "[maple]   enumerating %d file(s)\n", (int)files.size());
        uint32_t info = gmalloc(128);
        for (size_t k = 0; k < files.size(); k++) {
            int idx = -1; v->find(files[k].name, nullptr, &idx); if (idx < 0) continue;
            memset(G + info, 0, 128);
            uint32_t hdr = mv_hdr(v, idx); uint8_t blob[64] = {}; v->read(idx, 0, blob, std::min<uint32_t>(hdr, 64u));
            memcpy(G + info, blob, 20);                                  // the stored descriptor: sizes at the front
            wr32(info + 8, files[k].blocks); wr32(info + 12, 0);
            memset(G + info + 20, 0, 16); memcpy(G + info + 20, files[k].name, strnlen(files[k].name, 12));
            fprintf(stderr, "[maple]   file '%s' %d blocks\n", files[k].name, files[k].blocks);
            uint32_t r = guest_call(c, a1, th, (uint32_t)files[k].blocks, info, a2);
            if (!r) break;
        }
        gfree(info); RET(0); return; }
    case 8: {   // CreateFile(out, desc): desc is the game's descriptor blob; its first word is the blob size, +16 the data size, +20 the name
        std::string name = maple_name(a2 + 20); uint32_t hdr = rd32(a2), dsz = rd32(a2 + 16);
        fprintf(stderr, "[maple]   create '%s' header %u data %u\n", name.c_str(), hdr, dsz);
        if (name.empty() || hdr < 32 || hdr > 0x8000 || dsz > 0x40000) { fprintf(stderr, "[maple]   create refused (bad descriptor)\n"); RET(MAPLE_E_FAIL); return; }
        int old; if (v->find(name.c_str(), nullptr, &old)) { v->remove(old); fprintf(stderr, "[maple]   replaced the existing file\n"); }
        uint32_t total = hdr + dsz; int idx = mv_make(v, name, total, hdr);
        if (idx < 0) { fprintf(stderr, "[maple]   create failed: card full (%d blocks free, need %u)\n", v->free_blocks(), (total + 511) / 512); RET(MAPLE_E_FAIL); return; }
        v->write(idx, 0, G + a2, hdr); v->save();
        wr32(a1, maple_new_file(port, name)); RET(0); return; }
    case 10: {  // OpenFile(out, name)
        std::string name = maple_name(a2); int idx;
        if (!v->find(name.c_str(), nullptr, &idx)) { fprintf(stderr, "[maple]   open '%s': not on the card\n", name.c_str()); if (a1) wr32(a1, 0); RET(MAPLE_E_FAIL); return; }
        fprintf(stderr, "[maple]   open '%s' ok\n", name.c_str());
        wr32(a1, maple_new_file(port, name)); RET(0); return; }
    default:
        fprintf(stderr, "[maple]   (slot %d is not implemented)\n", slot); RET(MAPLE_E_FAIL); return;
    }
}
static void maple_file_slot(Cpu& c, int slot) {
    uint32_t th = ARG(0), a1 = ARG(1), a2 = ARG(2), a3 = ARG(3);
    auto it = g_objs.find(th); MapleFile* f = it == g_objs.end() ? nullptr : (MapleFile*)it->second.data;
    Vmu* v = f ? maple_card(f->card) : nullptr; int idx = -1;
    if (!v || !v->find(f->name, nullptr, &idx)) { fprintf(stderr, "[maple] File::slot%d on a file that is gone\n", slot); RET(MAPLE_E_FAIL); return; }
    uint32_t hdr = mv_hdr(v, idx);
    switch (slot) {
    case 4: {   // Read(offset, size, buf)
        std::vector<uint8_t> tmp(a2, 0); v->read(idx, hdr + a1, tmp.data(), a2); memcpy(G + a3, tmp.data(), a2);
        fprintf(stderr, "[maple] read '%s' offset %u size %u\n", f->name, a1, a2); RET(0); return; }
    case 5: {   // Write(offset, size, buf); grows the file if the game writes past its end
        uint32_t need = hdr + a1 + a2;
        if (need > mv_cap(v, idx)) {
            std::vector<uint8_t> old(mv_cap(v, idx)); v->read(idx, 0, old.data(), old.size());
            std::string nm = f->name; v->remove(idx); idx = mv_make(v, nm, need, hdr);
            if (idx < 0) { fprintf(stderr, "[maple] write '%s': card full\n", f->name); RET(MAPLE_E_FAIL); return; }
            v->write(idx, 0, old.data(), old.size());
        }
        v->write(idx, hdr + a1, G + a3, a2); v->save();
        fprintf(stderr, "[maple] write '%s' offset %u size %u (saved to %s)\n", f->name, a1, a2, v->path.c_str()); RET(0); return; }
    case 6: {   // Delete()
        v->remove(idx); v->save(); fprintf(stderr, "[maple] deleted '%s'\n", f->name); RET(0); return; }
    default:
        fprintf(stderr, "[maple] File::slot%d '%s' a1=%08x a2=%08x a3=%08x (not implemented)\n", slot, f->name, a1, a2, a3); RET(MAPLE_E_FAIL); return;
    }
}
#define MAPLE_SLOTS(N) \
    com_method("IMapleFlash::method" #N, [](Cpu& c) { maple_flash_slot(c, N); }); \
    com_method("IMapleFile::method" #N, [](Cpu& c) { maple_file_slot(c, N); });
static void maple_init() {
    define("IMapleDevice", 0x5e1a4a00, 0x0000, 0x4d41, "504c455f4445", { "QueryInterface", "AddRef", "Release" }, 3);
    define("IMapleFlash", 0x59c842a1, 0xc2b2, 0x11d1, "bb4d00c04fc324bc", { "QueryInterface", "AddRef", "Release" }, 16);
    define("IMapleFile", 0x5e1a4a01, 0x0000, 0x4d41, "504c455f4649", { "QueryInterface", "AddRef", "Release" }, 16);
    for (const char* n : { "IMapleDevice", "IMapleFlash", "IMapleFile" }) {
        com_method((std::string(n) + "::QueryInterface").c_str(), unk_qi);
        com_method((std::string(n) + "::AddRef").c_str(), unk_addref);
        com_method((std::string(n) + "::Release").c_str(), unk_release);
    }
    MAPLE_SLOTS(3) MAPLE_SLOTS(4) MAPLE_SLOTS(5) MAPLE_SLOTS(6) MAPLE_SLOTS(7) MAPLE_SLOTS(8) MAPLE_SLOTS(9) MAPLE_SLOTS(10) MAPLE_SLOTS(11) MAPLE_SLOTS(12) MAPLE_SLOTS(13) MAPLE_SLOTS(14) MAPLE_SLOTS(15)
    hle_register("mapledev.dll!MapleEnumerateDevices", maple_enumerate);
    hle_register("mapledev.dll!MapleCreateDevice", maple_create);
}

void com_init() {
    // IUnknown part of every table
    const std::vector<std::string> U = { "QueryInterface", "AddRef", "Release" };
    auto with = [&](std::vector<std::string> more) { std::vector<std::string> v = U; v.insert(v.end(), more.begin(), more.end()); return v; };
    // DirectDraw family
    std::vector<std::string> dd1 = { "Compact", "CreateClipper", "CreatePalette", "CreateSurface", "DuplicateSurface", "EnumDisplayModes", "EnumSurfaces", "FlipToGDISurface", "GetCaps", "GetDisplayMode", "GetFourCCCodes", "GetGDISurface", "GetMonitorFrequency", "GetScanLine", "GetVerticalBlankStatus", "Initialize", "RestoreDisplayMode", "SetCooperativeLevel", "SetDisplayMode", "WaitForVerticalBlank" };
    std::vector<std::string> dd2 = dd1; dd2.push_back("GetAvailableVidMem");
    std::vector<std::string> dd4 = dd2; for (auto* m : { "GetSurfaceFromDC", "RestoreAllSurfaces", "TestCooperativeLevel", "GetDeviceIdentifier" }) dd4.push_back(m);
    define("IDirectDraw",  0x6C14DB80, 0xA733, 0x11CE, "A521" "0020AF0BE560", with(dd1), 23);
    define("IDirectDraw2", 0xB3A6F3E0, 0x2B43, 0x11CF, "A2DE" "00AA00B93356", with(dd2), 24);
    define("IDirectDraw4", 0x9C59509A, 0x39BD, 0x11D1, "8C4A" "00C04FD930C5", with(dd4), 28);
    std::vector<std::string> sf = { "AddAttachedSurface", "AddOverlayDirtyRect", "Blt", "BltBatch", "BltFast", "DeleteAttachedSurface", "EnumAttachedSurfaces", "EnumOverlayZOrders", "Flip", "GetAttachedSurface", "GetBltStatus", "GetCaps", "GetClipper", "GetColorKey", "GetDC", "GetFlipStatus", "GetOverlayPosition", "GetPalette", "GetPixelFormat", "GetSurfaceDesc", "Initialize", "IsLost", "Lock", "ReleaseDC", "Restore", "SetClipper", "SetColorKey", "SetOverlayPosition", "SetPalette", "Unlock", "UpdateOverlay", "UpdateOverlayDisplay", "UpdateOverlayZOrder" };
    std::vector<std::string> sf3 = sf; for (auto* m : { "GetDDInterface", "PageLock", "PageUnlock", "SetSurfaceDesc" }) sf3.push_back(m);
    std::vector<std::string> sf4 = sf3; for (auto* m : { "SetPrivateData", "GetPrivateData", "FreePrivateData", "GetUniquenessValue", "ChangeUniquenessValue" }) sf4.push_back(m);
    define("IDirectDrawSurface",  0x6C14DB81, 0xA733, 0x11CE, "A521" "0020AF0BE560", with(sf), 36);
    define("IDirectDrawSurface3", 0xDA044E00, 0x69B2, 0x11D0, "A1D5" "00AA00B8DFBB", with(sf3), 40);
    define("IDirectDrawSurface4", 0x0B2B8630, 0xAD35, 0x11D0, "8EA6" "00609797EA5B", with(sf4), 45);
    define("IDirectDrawPalette",  0x6C14DB84, 0xA733, 0x11CE, "A521" "0020AF0BE560", with({ "GetCaps", "GetEntries", "Initialize", "SetEntries" }), 7);
    define("IDirectDrawClipper",  0x6C14DB85, 0xA733, 0x11CE, "A521" "0020AF0BE560", with({ "GetClipList", "GetHWnd", "Initialize", "IsClipListChanged", "SetClipList", "SetHWnd" }), 9);
    // Direct3D
    define("IDirect3D3", 0xBB223240, 0xE72B, 0x11D0, "A9B4" "00AA00C0993E", with({ "EnumDevices", "CreateLight", "CreateMaterial", "CreateViewport", "FindDevice", "CreateDevice", "CreateVertexBuffer", "EnumZBufferFormats", "EvictManagedTextures" }), 12);
    define("IDirect3DDevice3", 0xB0AB3B60, 0x33D7, 0x11D1, "A981" "00C04FD7B174", with({ "GetCaps", "GetStats", "AddViewport", "DeleteViewport", "NextViewport", "EnumTextureFormats", "BeginScene", "EndScene", "GetDirect3D", "SetCurrentViewport", "GetCurrentViewport", "SetRenderTarget", "GetRenderTarget", "Begin", "BeginIndexed", "Vertex", "Index", "End", "GetRenderState", "SetRenderState", "GetLightState", "SetLightState", "SetTransform", "GetTransform", "MultiplyTransform", "DrawPrimitive", "DrawIndexedPrimitive", "SetClipStatus", "GetClipStatus", "DrawPrimitiveStrided", "DrawIndexedPrimitiveStrided", "DrawPrimitiveVB", "DrawIndexedPrimitiveVB", "ComputeSphereVisibility", "GetTexture", "SetTexture", "GetTextureStageState", "SetTextureStageState", "ValidateDevice" }), 42);
    define("IDirect3DViewport3", 0xB0AB3B61, 0x33D7, 0x11D1, "A981" "00C04FD7B174", with({ "Initialize", "GetViewport", "SetViewport", "TransformVertices", "LightElements", "SetBackground", "GetBackground", "SetBackgroundDepth", "GetBackgroundDepth", "Clear", "AddLight", "DeleteLight", "NextLight", "GetViewport2", "SetViewport2", "SetBackgroundDepth2", "GetBackgroundDepth2", "Clear2" }), 21);
    define("IDirect3DMaterial3", 0xCA9C46F4, 0xD3C5, 0x11D1, "B75A" "00600852B312", with({ "SetMaterial", "GetMaterial", "GetHandle" }), 6);
    define("IDirect3DTexture2", 0x93281502, 0x8CF8, 0x11D0, "89AB" "00A0C9054129", with({ "GetHandle", "PaletteChanged", "Load" }), 6);
    // DirectSound
    define("IDirectSound", 0x279AFA83, 0x4981, 0x11CE, "A521" "0000500E4D64", with({ "CreateSoundBuffer", "GetCaps", "DuplicateSoundBuffer", "SetCooperativeLevel", "Compact", "GetSpeakerConfig", "SetSpeakerConfig", "Initialize" }), 11);
    define("IDirectSoundBuffer", 0x279AFA85, 0x4981, 0x11CE, "A521" "0000500E4D64", with({ "GetCaps", "GetCurrentPosition", "GetFormat", "GetVolume", "GetPan", "GetFrequency", "GetStatus", "Initialize", "Lock", "Play", "SetCurrentPosition", "SetFormat", "SetVolume", "SetPan", "SetFrequency", "Stop", "Unlock", "Restore" }), 21);
    define("IDirectSoundNotify", 0xB0210783, 0x89CD, 0x11D0, "AF08" "00A0C925CD16", with({ "SetNotificationPositions" }), 4);
    // DirectInput
    define("IDirectInputW", 0x89521361, 0xAA8A, 0x11CF, "BFC7" "444553540000", with({ "CreateDevice", "EnumDevices", "GetDeviceStatus", "RunControlPanel", "Initialize" }), 8);
    define("IDirectInput2W", 0x5944E663, 0xAA8A, 0x11CF, "BFC7" "444553540000", with({ "CreateDevice", "EnumDevices", "GetDeviceStatus", "RunControlPanel", "Initialize", "FindDevice" }), 9);
    define("IDirectInputDeviceW", 0x5944E681, 0xC92E, 0x11CF, "BFC7" "444553540000", with({ "GetCapabilities", "EnumObjects", "GetProperty", "SetProperty", "Acquire", "Unacquire", "GetDeviceState", "GetDeviceData", "SetDataFormat", "SetEventNotification", "SetCooperativeLevel", "GetObjectInfo", "GetDeviceInfo", "RunControlPanel", "Initialize" }), 18);
    define("IDirectInputDevice2W", 0x5944E683, 0xC92E, 0x11CF, "BFC7" "444553540000", with({ "GetCapabilities", "EnumObjects", "GetProperty", "SetProperty", "Acquire", "Unacquire", "GetDeviceState", "GetDeviceData", "SetDataFormat", "SetEventNotification", "SetCooperativeLevel", "GetObjectInfo", "GetDeviceInfo", "RunControlPanel", "Initialize", "CreateEffect", "EnumEffects", "GetEffectInfo", "GetForceFeedbackState", "SendForceFeedbackCommand", "EnumCreatedEffectObjects", "Escape", "Poll", "SendDeviceData" }), 26);
    // IUnknown methods of every interface
    for (auto* i : g_ifaces) {
        com_method((i->name + "::QueryInterface").c_str(), unk_qi);
        com_method((i->name + "::AddRef").c_str(), unk_addref);
        com_method((i->name + "::Release").c_str(), unk_release);
    }
    com_method("IDirectDraw4::EnumDisplayModes", dd4_EnumDisplayModes);
    com_method("IDirectDraw4::GetCaps", dd4_GetCaps);
    com_method("IDirectDraw4::GetAvailableVidMem", dd4_GetAvailableVidMem);
    com_method("IDirectDraw4::SetCooperativeLevel", ok0);
    com_method("IDirectDraw4::SetDisplayMode", dd4_SetDisplayMode);
    com_method("IDirectDraw4::GetDisplayMode", dd4_GetDisplayMode);
    com_method("IDirectDraw4::CreateSurface", dd4_CreateSurface);
    com_method("IDirectDraw4::TestCooperativeLevel", ok0);
    com_method("IDirectDraw4::RestoreAllSurfaces", ok0);
    com_method("IDirectDraw4::WaitForVerticalBlank", ok0);
    com_method("IDirectDraw4::RestoreDisplayMode", ok0);
    for (const char* n : { "IDirectDrawSurface3", "IDirectDrawSurface4" }) {
        std::string p = std::string(n) + "::";
        com_method((p + "GetAttachedSurface").c_str(), sf_GetAttachedSurface);
        com_method((p + "Lock").c_str(), sf_Lock);
        com_method((p + "Unlock").c_str(), ok0);
        com_method((p + "GetSurfaceDesc").c_str(), sf_GetSurfaceDesc);
        com_method((p + "GetPixelFormat").c_str(), sf_GetPixelFormat);
        com_method((p + "Blt").c_str(), sf_Blt);
        com_method((p + "BltFast").c_str(), sf_BltFast);
        com_method((p + "Flip").c_str(), sf_Flip);
        com_method((p + "IsLost").c_str(), ok0);
        com_method((p + "Restore").c_str(), ok0);
        com_method((p + "SetColorKey").c_str(), ok0);
        com_method((p + "SetPalette").c_str(), ok0);
        com_method((p + "AddAttachedSurface").c_str(), sf_AddAttached);
        com_method((p + "GetCaps").c_str(), sf_GetCaps);
        com_method((p + "DeleteAttachedSurface").c_str(), ok0);
        com_method((p + "SetClipper").c_str(), ok0);
        com_method((p + "PageLock").c_str(), ok0);
        com_method((p + "PageUnlock").c_str(), ok0);
    }
    com_method("IDirect3D3::EnumDevices", d3d_EnumDevices);
    com_method("IDirect3D3::CreateDevice", d3d_CreateDevice2);
    com_method("IDirect3D3::CreateViewport", d3d_CreateViewport);
    com_method("IDirect3D3::CreateMaterial", d3d_CreateMaterial);
    com_method("IDirect3DMaterial3::SetMaterial", ok0);
    com_method("IDirect3DMaterial3::GetHandle", mat_GetHandle);
    com_method("IDirect3DDevice3::GetCaps", dev_GetCaps);
    com_method("IDirect3DDevice3::EnumTextureFormats", dev_EnumTextureFormats);
    com_method("IDirect3DDevice3::SetRenderState", dev_SetRenderState);
    com_method("IDirect3DTexture2::GetHandle", tex_GetHandle);
    com_method("IDirect3DTexture2::Load", tex_Load);
    com_method("IDirect3DTexture2::PaletteChanged", ok0);
    com_method("IDirect3DDevice3::SetTextureStageState", dev_SetTextureStageState);
    com_method("IDirect3DDevice3::SetTexture", dev_SetTexture);
    com_method("IDirect3DDevice3::SetTransform", dev_SetTransform);
    com_method("IDirect3DDevice3::DrawPrimitive", dev_DrawPrimitive);
    com_method("IDirect3DDevice3::DrawIndexedPrimitive", dev_DrawIndexedPrimitive);
    com_method("IDirect3DViewport3::SetViewport2", vp_SetViewport2);
    com_method("IDirect3DViewport3::Clear2", vp_Clear2);
    for (const char* n : { "AddViewport", "DeleteViewport", "SetCurrentViewport", "BeginScene", "EndScene", "SetLightState", "ValidateDevice", "SetRenderTarget" })
        com_method((std::string("IDirect3DDevice3::") + n).c_str(), ok0);
    for (const char* n : { "Initialize", "SetViewport", "SetBackground", "SetBackgroundDepth", "Clear", "AddLight" })
        com_method((std::string("IDirect3DViewport3::") + n).c_str(), ok0);
    com_method("IDirect3D3::EnumZBufferFormats", d3d_EnumZBufferFormats);
    // entry points that create objects
    hle_register("ddraw.dll!DirectDrawEnumerateW", dd_enumerate);
    hle_register("ddraw.dll!DirectDrawCreate", dd_create);
    hle_register("dinputx.dll!DirectInputCreateW", di_create);
    hle_register("dsound.dll!DirectSoundCreate", ds_create);
    com_method("IDirectSound::CreateSoundBuffer", ds_CreateSoundBuffer);
    for (const char* n : { "GetCaps", "SetCooperativeLevel", "Compact", "GetSpeakerConfig", "SetSpeakerConfig", "Initialize" }) com_method((std::string("IDirectSound::") + n).c_str(), ok0);
    com_method("IDirectSoundBuffer::Lock", dsb_Lock);
    com_method("IDirectSoundBuffer::GetCurrentPosition", dsb_GetCurrentPosition);
    com_method("IDirectSoundBuffer::GetStatus", dsb_GetStatus);
    com_method("IDirectSoundBuffer::Play", dsb_Play);
    com_method("IDirectSoundBuffer::Stop", dsb_Stop);
    com_method("IDirectSoundBuffer::SetCurrentPosition", dsb_SetCurrentPosition);
    com_method("IDirectSoundBuffer::SetFormat", dsb_SetFormat);
    com_method("IDirectSound::DuplicateSoundBuffer", ds_Duplicate);
    com_method("IDirectSoundBuffer::SetVolume", dsb_SetVolume);
    com_method("IDirectSoundBuffer::SetPan", dsb_SetPan);
    com_method("IDirectSoundBuffer::Unlock", dsb_Unlock);
    com_method("IDirectSoundBuffer::GetFormat", dsb_GetFormat);
    com_method("IDirectSoundBuffer::GetCaps", dsb_GetCaps);
    for (const char* n : { "Initialize", "Restore" }) com_method((std::string("IDirectSoundBuffer::") + n).c_str(), ok0);
    com_method("IDirectSoundBuffer::GetFrequency", dsb_GetFrequency); com_method("IDirectSoundBuffer::SetFrequency", dsb_SetFrequency);
    com_method("IDirectSoundBuffer::GetVolume", dsb_GetVolume); com_method("IDirectSoundBuffer::GetPan", dsb_GetPan);
    com_method("IDirectSoundNotify::SetNotificationPositions", dsn_SetNotificationPositions);
    maple_init();
    for (const char* iface : { "IDirectInputW", "IDirectInput2W" }) {
        com_method((std::string(iface) + "::CreateDevice").c_str(), di_CreateDevice);
        com_method((std::string(iface) + "::EnumDevices").c_str(), di_EnumDevices);
        for (const char* n : { "GetDeviceStatus", "RunControlPanel", "Initialize" }) com_method((std::string(iface) + "::" + n).c_str(), ok0);
    }
    for (const char* iface : { "IDirectInputDeviceW", "IDirectInputDevice2W" }) {
        com_method((std::string(iface) + "::GetDeviceState").c_str(), di_GetDeviceState);
        com_method((std::string(iface) + "::GetDeviceData").c_str(), di_GetDeviceData);
#define DILOG(NAME) com_method((std::string(iface) + "::" #NAME).c_str(), [](Cpu& c) { static int k = 0; if (k++ < 3) fprintf(stderr, "[input] device " #NAME " (%08x %08x %08x)\n", ARG(1), ARG(2), ARG(3)); RET(0); });
        DILOG(Acquire) DILOG(Unacquire) DILOG(SetDataFormat) DILOG(SetCooperativeLevel) DILOG(SetProperty) DILOG(Poll)
        com_method((std::string(iface) + "::GetProperty").c_str(), [](Cpu& c) {
            uint32_t p = ARG(2); static std::map<uint32_t, uint32_t> ids; if (!ids.count(ARG(0))) { uint32_t n = (uint32_t)ids.size(); ids[ARG(0)] = n; }
            uint32_t id = ids[ARG(0)];     // each device gets its own pad number: keyboard 0, controller 1
            fprintf(stderr, "[input] device %08x GetProperty %u -> %u\n", ARG(0), ARG(1), id); if (p) wr32(p + 16, id); RET(0); }); DILOG(GetCapabilities)
        com_method((std::string(iface) + "::EnumObjects").c_str(), [](Cpu& c) {
            // the controller reports 2 axes (X, Y) and 22 buttons whose wUsage is 0xff00+k (the game builds its button map from that)
            uint32_t cb = ARG(1), ref = ARG(2);
            static int k = 0; if (k++ < 3) fprintf(stderr, "[input] device EnumObjects cb %08x ref %08x\n", cb, ref);
            if (!cb) { RET(0); return; }
            uint32_t o = gmalloc(1200);
            auto emit = [&](uint32_t type, uint32_t ofs, const uint8_t* guid, uint32_t usage) {
                memset(G + o, 0, 1200); wr32(o, 0x24C);
                if (guid) memcpy(G + o + 4, guid, 16);
                wr32(o + 20, ofs); wr32(o + 24, type); wr16(o + 0x236, usage);
                Cpu n2 = c; n2.r[4] = o; n2.r[5] = ref; n2.pr = 0; call_guest(n2, cb);
                return n2.r[0] != 0;
            };
            static const uint8_t gx[16] = {0xe0,0x02,0x6d,0xa3,0xf3,0xc9,0xcf,0x11,0xbf,0xc7,0x44,0x45,0x53,0x54,0,0};
            static const uint8_t gy[16] = {0xe1,0x02,0x6d,0xa3,0xf3,0xc9,0xcf,0x11,0xbf,0xc7,0x44,0x45,0x53,0x54,0,0};
            bool go = emit(0x00000002 | (0 << 8), 0, gx, 0);
            if (go) go = emit(0x00000002 | (1 << 8), 4, gy, 0);
            for (int b = 0; b < 22 && go; b++) go = emit(0x00000004 | (b << 8), 48 + b, nullptr, 0xff00 + b);
            RET(0);
        });
        DILOG(EnumObjects_unused)
        for (const char* n : { "SetEventNotification", "GetObjectInfo", "GetDeviceInfo", "RunControlPanel", "Initialize" })
            com_method((std::string(iface) + "::" + n).c_str(), ok0);
    }
    for (const char* n : { "platutil.dll!ResetToFirmware", "ole32.dll!CoCreateInstance" })
        hle_register(n, unimpl_entry);
}
