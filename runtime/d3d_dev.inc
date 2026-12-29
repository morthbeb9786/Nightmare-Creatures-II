// d3d_dev.inc: the Direct3D device (state, vertex decoding, drawing). Included by com.cpp. Our own code.
#include "raster.h"
#include "display.h"

struct Dev {
    Surf* rt = nullptr;
    RState rs;
    Surf* tex = nullptr;
    float M[3][16];                         // world, view, projection
    int vx = 0, vy = 0, vw = 640, vh = 480;
    uint64_t draws = 0, tris = 0;
};
static Dev* g_dev = nullptr;
static void mat_identity(float* m) { memset(m, 0, 64); m[0] = m[5] = m[10] = m[15] = 1; }
static void mat_mul(const float* a, const float* b, float* o) {
    float t[16];
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) t[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
    memcpy(o, t, 64);
}
static float f_at(uint32_t a) { float f; memcpy(&f, G + a, 4); return f; }
static float u2fl(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

static RTarget make_target(Dev* d) {
    RTarget t; Surf* s = d->rt;
    t.color = G + s->mem; t.pitch = s->pitch; t.w = s->w; t.h = s->h;
    if (s->z) { t.depth = G + s->z->mem; t.dpitch = s->z->pitch; }
    t.cx0 = std::max(0, d->vx); t.cy0 = std::max(0, d->vy); t.cx1 = std::min((int)s->w, d->vx + d->vw); t.cy1 = std::min((int)s->h, d->vy + d->vh);
    return t;
}
static void d3d_CreateDevice2(Cpu& c) {
    Dev* d = new Dev; d->rt = surf_of(ARG(2));
    for (int i = 0; i < 3; i++) mat_identity(d->M[i]);
    if (d->rt) { d->vw = d->rt->w; d->vh = d->rt->h; gpu_set_logical((int)d->rt->w, (int)d->rt->h); }
    g_dev = d;
    fprintf(stderr, "[d3d] device created, target %ux%u\n", d->rt ? d->rt->w : 0, d->rt ? d->rt->h : 0);
    wr32(ARG(3), com_new("IDirect3DDevice3", d)); RET(0);
}
// The texture the device has set stays alive until another one is set (as in Direct3D, where SetTexture holds a reference).
static void dev_set_tex(Dev* d, Surf* t) {
    if (t == d->tex) return;
    if (t) g_surf_users[t]++;
    Surf* old = d->tex; d->tex = t;
    if (old) surf_unref(old);
}
static std::map<uint32_t, Surf*> g_texh; static uint32_t g_texh_next = 0x100;
static void tex_GetHandle(Cpu& c) {
    Surf* s = surf_of(ARG(0)); uint32_t h = g_texh_next++; g_texh[h] = s; if (s) g_surf_users[s]++; wr32(ARG(2), h);   // a handle keeps its texture for good
    fprintf(stderr, "[d3d] texture handle %u -> %ux%u\n", h, s ? s->w : 0, s ? s->h : 0); RET(0);
}
static void tex_Load(Cpu& c) {
    Surf* d = surf_of(ARG(0)); Surf* s = surf_of(ARG(1));
    if (d && s && d->pitch == s->pitch && d->h == s->h) memcpy(G + d->mem, G + s->mem, d->pitch * d->h);
    RET(0);
}
static void dev_SetRenderState(Cpu& c) {
    Dev* d = g_dev; if (!d) { RET(0); return; }
    uint32_t st = ARG(1), v = ARG(2); RState& r = d->rs;
    switch (st) {
    case 1: { auto it = g_texh.find(v); dev_set_tex(d, it == g_texh.end() ? nullptr : it->second); break; }
    case 3: r.addr = v == 3 ? 3 : 1; break;
    case 7: r.zenable = v != 0; break;
    case 14: r.zwrite = v != 0; break;
    case 15: r.atest = v != 0; break;
    case 17: r.linear = v >= 2; break;
    case 19: r.srcblend = v; break;
    case 20: r.dstblend = v; break;
    case 21: if (v == 1 || v == 7) { r.colorop = 2; r.colorarg1 = 2; } else { r.colorop = 4; r.colorarg1 = 2; r.colorarg2 = 1; } break;
    case 22: r.cull = v; break;
    case 23: r.zfunc = v; break;
    case 24: r.aref = v; break;
    case 25: r.afunc = v; break;
    case 27: r.ablend = v != 0; break;
    case 60: r.tfactor = v; break;
    default: break;
    }
    RET(0);
}
static void dev_SetTextureStageState(Cpu& c) {
    Dev* d = g_dev; if (!d || ARG(1) != 0) { RET(0); return; }
    uint32_t t = ARG(2), v = ARG(3); RState& r = d->rs;
    switch (t) {
    case 1: r.colorop = v; break; case 2: r.colorarg1 = v & 7; break; case 3: r.colorarg2 = v & 7; break;
    case 4: r.alphaop = v; break; case 5: r.alphaarg1 = v & 7; break; case 6: r.alphaarg2 = v & 7; break;
    default: break;
    }
    RET(0);
}
static void dev_SetTexture(Cpu& c) {
    Dev* d = g_dev; if (!d) { RET(0); return; }
    static int n = 0;
    if (ARG(1) == 0) dev_set_tex(d, ARG(2) ? surf_of(ARG(2)) : nullptr);
    if (n++ < 12) fprintf(stderr, "[d3d] SetTexture stage=%u obj=%08x -> %s %ux%u pf=%x/%u\n", ARG(1), ARG(2), d->tex ? "surface" : "none", d->tex ? d->tex->w : 0, d->tex ? d->tex->h : 0, d->tex ? d->tex->pf[1] : 0, d->tex ? d->tex->pf[3] : 0);
    RET(0);
}
static void dev_SetTransform(Cpu& c) {
    Dev* d = g_dev; uint32_t t = ARG(1);
    if (d && t >= 1 && t <= 3) for (int i = 0; i < 16; i++) d->M[t - 1][i] = f_at(ARG(2) + 4 * i);
    RET(0);
}
static void vp_SetViewport2(Cpu& c) {
    Dev* d = g_dev; uint32_t p = ARG(1); if (!d) { RET(0); return; }
    d->vx = rd32(p + 4); d->vy = rd32(p + 8); d->vw = rd32(p + 12); d->vh = rd32(p + 16);
    RET(0);
}
static void vp_Clear2(Cpu& c) {
    Dev* d = g_dev; if (!d || !d->rt) { RET(0); return; }
    g_dbg_clears++;
    uint32_t n = ARG(1), rects = ARG(2), flags = ARG(3), color = STACKARG(0); float z = u2fl(STACKARG(1));
    if (gpu_render_active()) {
        uint32_t lw = d->rt->w, lh = d->rt->h;
        if (n == 0 || !rects) gpu_clear(flags & 1, flags & 2, color, 0, 0, (int)lw, (int)lh);
        else for (uint32_t i = 0; i < n; i++) gpu_clear(flags & 1, flags & 2, color, (int)rd32(rects + 16 * i), (int)rd32(rects + 16 * i + 4), (int)rd32(rects + 16 * i + 8), (int)rd32(rects + 16 * i + 12));
        RET(0); return;
    }
    RTarget t = make_target(d);
    if (n == 0 || !rects) rast::clear(t, flags & 1, flags & 2, color, z, 0, 0, t.w, t.h);
    else for (uint32_t i = 0; i < n; i++) rast::clear(t, flags & 1, flags & 2, color, z, rd32(rects + 16 * i), rd32(rects + 16 * i + 4), rd32(rects + 16 * i + 8), rd32(rects + 16 * i + 12));
    RET(0);
}

// ---- vertices ------------------------------------------------------------------------------------------------
struct CV { float x, y, z, w, u, v; uint32_t col, spec; };
static uint32_t fvf_stride(uint32_t fvf) {
    uint32_t s = (fvf & 4) ? 16 : (fvf & 2) ? 12 : 0;
    if (fvf & 0x10) s += 12; if (fvf & 0x40) s += 4; if (fvf & 0x80) s += 4;
    s += 8 * ((fvf >> 8) & 15); return s;
}
static void decode_vertex(Dev* d, uint32_t fvf, uint32_t a, CV& o) {
    uint32_t p = a; memset(&o, 0, sizeof o); o.col = 0xffffffff; o.w = 1;
    bool tl = (fvf & 4) != 0;
    if (tl) { o.x = f_at(p); o.y = f_at(p + 4); o.z = f_at(p + 8); o.w = f_at(p + 12); p += 16; }   // w holds rhw here
    else if (fvf & 2) { o.x = f_at(p); o.y = f_at(p + 4); o.z = f_at(p + 8); p += 12; }
    if (fvf & 0x10) p += 12;
    if (fvf & 0x40) { o.col = rd32(p); p += 4; }
    if (fvf & 0x80) { o.spec = rd32(p); p += 4; }
    if (((fvf >> 8) & 15) >= 1) { o.u = f_at(p); o.v = f_at(p + 4); }
}
static void emit_tri(Dev* d, uint32_t fvf, const CV& a, const CV& b, const CV& c3) {
    RTarget t = make_target(d);
    RTex tx; const RTex* txp = nullptr;
    const bool gpu = gpu_render_active(); GpuTexSrc gts; bool has_gts = false;
    static thread_local std::vector<uint16_t> dcy; static thread_local std::vector<uint8_t> dcy_rgb;
    if (d->tex && d->tex->pf[2] == 0x30594344u && (d->tex->pf[1] & 4)) {      // movie surface in the Dreamcast YUV format: use the host-decoded picture
        int mw = 0, mh = 0; static thread_local long ser = -1, ser_done = -2; static thread_local const void* ser_tex = nullptr;
        if (movie_current_frame(dcy_rgb, mw, mh, ser)) {
            const int TW = d->tex->w, TH = d->tex->h;
            if (ser != ser_done || ser_tex != d->tex) { ser_done = ser; ser_tex = d->tex; dcy.assign((size_t)TW * TH, 0);
            for (int y = 0; y < TH; y++) for (int x = 0; x < TW; x++) {      
                if (x >= mw || y >= mh) continue;                            // the picture sits 1:1 in the top-left corner, as the hardware converter leaves it
                const uint8_t* px = &dcy_rgb[((size_t)y * mw + x) * 3];
                dcy[(size_t)y * TW + x] = (uint16_t)(((px[0] >> 3) << 11) | ((px[1] >> 2) << 5) | (px[2] >> 3));
            } }
            static uint32_t pf565[8] = { 32, 0x40, 0, 16, 0xF800, 0x07E0, 0x001F, 0 };
            if (gpu) { gts.key = d->tex; gts.movie = true; gts.pix565 = dcy.data(); gts.w = TW; gts.h = TH; gts.serial = ser; has_gts = true; }
            else { tx.p = (const uint8_t*)dcy.data(); tx.w = TW; tx.h = TH; tx.pitch = TW * 2; tx.setup(pf565); txp = &tx; }
        }
    }
    if (!txp && !has_gts && d->tex && d->tex->mem) {
        if (gpu) { gts.key = d->tex; gts.mem = G + d->tex->mem; gts.w = (int)d->tex->w; gts.h = (int)d->tex->h; gts.pitch = (int)d->tex->pitch; memcpy(gts.pf, d->tex->pf, sizeof gts.pf); has_gts = true; }
        else { tx.p = G + d->tex->mem; tx.w = d->tex->w; tx.h = d->tex->h; tx.pitch = d->tex->pitch; tx.setup(d->tex->pf); txp = &tx; }
    }
    // every finished triangle goes through here: to the GPU renderer, or to the software rasteriser
    auto tri = [&](const RVert& v0, const RVert& v1, const RVert& v2) {
        if (!gpu) { rast::triangle(t, d->rs, txp, v0, v1, v2); return; }
        GpuState gs; const RState& r = d->rs;
        gs.zenable = r.zenable; gs.zwrite = r.zwrite; gs.ablend = r.ablend; gs.atest = r.atest; gs.colorwrite = true; gs.zfunc = r.zfunc; gs.srcblend = r.srcblend; gs.dstblend = r.dstblend;
        gs.aref = r.aref; gs.afunc = r.afunc; gs.cull = r.cull; gs.tfactor = r.tfactor; gs.colorop = r.colorop; gs.colorarg1 = r.colorarg1; gs.colorarg2 = r.colorarg2;
        gs.alphaop = r.alphaop; gs.alphaarg1 = r.alphaarg1; gs.alphaarg2 = r.alphaarg2; gs.addr = r.addr;
        GpuVert gv[3] = { { v0.x, v0.y, v0.rhw, v0.u, v0.v, v0.col }, { v1.x, v1.y, v1.rhw, v1.u, v1.v, v1.col }, { v2.x, v2.y, v2.rhw, v2.u, v2.v, v2.col } };
        gpu_tri(gs, has_gts ? &gts : nullptr, gv, t.cx0, t.cy0, t.cx1, t.cy1);
    };
    d->tris++;
    if ((fvf & 4) && (a.w <= 1e-6f || b.w <= 1e-6f || c3.w <= 1e-6f)) {
        // pre-transformed vertices with one or more behind the camera (negative rhw): the hardware clips them. Rebuild the
        // homogeneous coordinates (x/rhw, y/rhw, z/rhw, 1/rhw), cut the polygon at w = 1e-4 and project what is left.
        struct H { float x, y, z, w, u, v; uint32_t col, spec; };
        H in[3]; const CV* src3[3] = { &a, &b, &c3 };
        for (int i = 0; i < 3; i++) {
            const CV& s = *src3[i]; float w = std::fabs(s.w) < 1e-12f ? 1e12f : 1.f / s.w;
            in[i] = { s.x * w, s.y * w, s.z * w, w, s.u, s.v, s.col, s.spec };
        }
        const float WN = 1e-4f; H out[6]; int k = 0;
        for (int i = 0; i < 3; i++) {
            const H& p = in[i]; const H& q = in[(i + 1) % 3]; bool pin = p.w >= WN, qin = q.w >= WN;
            if (pin) out[k++] = p;
            if (pin != qin) {
                float t = (WN - p.w) / (q.w - p.w); H r;
                r.x = p.x + (q.x - p.x) * t; r.y = p.y + (q.y - p.y) * t; r.z = p.z + (q.z - p.z) * t; r.w = WN;
                r.u = p.u + (q.u - p.u) * t; r.v = p.v + (q.v - p.v) * t; r.col = p.col; r.spec = p.spec; out[k++] = r;
            }
        }
        if (k < 3) return;
        RVert rv[6];
        for (int i = 0; i < k; i++) { float iw = 1.f / out[i].w; rv[i] = { out[i].x * iw, out[i].y * iw, out[i].z * iw, iw, out[i].u, out[i].v, out[i].col, out[i].spec }; }
        for (int i = 1; i + 1 < k; i++) tri(rv[0], rv[i], rv[i + 1]);
        return;
    }
    if (fvf & 4) {
        RVert v[3]; const CV* in[3] = { &a, &b, &c3 };
        for (int i = 0; i < 3; i++) {
            // The Dreamcast ignores z of pre-transformed vertices and sorts by rhw. 2D overlays (menu frame, text, fades) come with z<=0 and a large
            // rhw, so with the inverted depth test they were hidden behind the 3D scene. Treat them as nearest.
            float zz = in[i]->z;
            v[i] = { in[i]->x, in[i]->y, zz, in[i]->w, in[i]->u, in[i]->v, in[i]->col, in[i]->spec }; }
        tri(v[0], v[1], v[2]); return;
    }
    // untransformed: world * view * projection, clip against the near plane, map to the viewport
    float m[16]; mat_mul(d->M[0], d->M[1], m); mat_mul(m, d->M[2], m);
    CV poly[8]; int n = 3; const CV* src[3] = { &a, &b, &c3 };
    for (int i = 0; i < 3; i++) {
        const CV& s = *src[i]; CV& o = poly[i];
        o.x = s.x * m[0] + s.y * m[4] + s.z * m[8] + m[12]; o.y = s.x * m[1] + s.y * m[5] + s.z * m[9] + m[13];
        o.z = s.x * m[2] + s.y * m[6] + s.z * m[10] + m[14]; o.w = s.x * m[3] + s.y * m[7] + s.z * m[11] + m[15];
        o.u = s.u; o.v = s.v; o.col = s.col; o.spec = s.spec;
    }
    CV out[8]; int k = 0;
    for (int i = 0; i < n; i++) {
        const CV& p = poly[i]; const CV& q = poly[(i + 1) % n];
        bool pin = p.z >= 0 && p.w > 1e-6f, qin = q.z >= 0 && q.w > 1e-6f;
        if (pin) out[k++] = p;
        if (pin != qin) {
            float tpar = (0 - p.z) / (q.z - p.z); CV r;
            r.x = p.x + (q.x - p.x) * tpar; r.y = p.y + (q.y - p.y) * tpar; r.z = 0; r.w = p.w + (q.w - p.w) * tpar;
            r.u = p.u + (q.u - p.u) * tpar; r.v = p.v + (q.v - p.v) * tpar; r.col = p.col; r.spec = p.spec;
            if (k < 8) out[k++] = r;
        }
    }
    if (k < 3) return;
    RVert rv[8];
    for (int i = 0; i < k; i++) {
        float iw = 1.f / out[i].w;
        rv[i] = { d->vx + (out[i].x * iw * 0.5f + 0.5f) * d->vw, d->vy + (1.f - (out[i].y * iw * 0.5f + 0.5f)) * d->vh, out[i].z * iw, iw, out[i].u, out[i].v, out[i].col, out[i].spec };
    }
    for (int i = 1; i + 1 < k; i++) tri(rv[0], rv[i], rv[i + 1]);
}
// ---- developer capture (F9): the draws of the next frame, listed with their states, plus each texture and a wireframe overview, in logs\capture_NNN ----
// It is only used to find out why something draws wrongly; nothing here changes how the game looks.
static std::atomic<int> g_cap_arm{0}; static uint64_t g_cap_arm_flip = 0;
static uint64_t g_cap_flip = ~0ull; static int g_cap_n = 0, g_cap_ns = 0, g_cap_tex_n = 0;
static FILE* g_cap_f = nullptr; static std::vector<uint8_t> g_cap_over; static std::set<const void*> g_cap_tex;
void d3d_capture_arm() { g_cap_arm_flip = g_flips; g_cap_arm = 1; }
static void cap_bmp(const char* nm, const uint8_t* bgr, int W, int H) {
    FILE* f = fopen(nm, "wb"); if (!f) return; const int rowb = (W * 3 + 3) & ~3; uint32_t size = 54 + rowb * H; uint8_t hd[54] = { 'B', 'M' };
    memcpy(hd + 2, &size, 4); uint32_t off = 54; memcpy(hd + 10, &off, 4); uint32_t ih = 40; memcpy(hd + 14, &ih, 4);
    int32_t BW = W, BH = H; memcpy(hd + 18, &BW, 4); memcpy(hd + 22, &BH, 4); hd[26] = 1; hd[28] = 24; fwrite(hd, 1, 54, f);
    std::vector<uint8_t> row(rowb, 0);
    for (int y = H - 1; y >= 0; y--) { memcpy(row.data(), bgr + (size_t)y * W * 3, (size_t)W * 3); fwrite(row.data(), 1, rowb, f); }
    fclose(f);
}
static void cap_finish() {
    if (!g_cap_f) { g_cap_flip = ~0ull; return; }
    fclose(g_cap_f); g_cap_f = nullptr;
    char nm[200]; snprintf(nm, sizeof nm, "logs/capture_%03d/overview.bmp", g_cap_n); cap_bmp(nm, g_cap_over.data(), 640, 480);
    fprintf(stderr, "[capture] saved logs\\capture_%03d (%d draws)\n", g_cap_n, g_cap_ns);
    g_cap_flip = ~0ull;
}
static void cap_begin() {
    std::error_code ec; int n = 1; char dir[200];
    for (;; n++) { snprintf(dir, sizeof dir, "logs/capture_%03d", n); if (!std::filesystem::exists(dir, ec)) break; if (n > 999) return; }
    std::filesystem::create_directories(dir, ec);
    g_cap_n = n; g_cap_ns = 0; g_cap_tex_n = 0; g_cap_tex.clear(); g_cap_over.assign(640 * 480 * 3, 0);
    char nm[220]; snprintf(nm, sizeof nm, "%s/draws.txt", dir); g_cap_f = fopen(nm, "w");
    if (g_cap_f) fprintf(g_cap_f, "capture %d: the draws of flip %llu, in the order the game made them\n(type 4 = triangle list, 5 = strip, 6 = fan; anything else is not drawn by us yet; colour = the line colour of that draw in overview.bmp)\n\n", n, (unsigned long long)g_flips);
    g_cap_flip = g_flips;
}
static void cap_tex(Dev* d, int ns) {
    if (!d->tex || g_cap_tex_n >= 60 || !g_cap_tex.insert(d->tex).second) return;
    g_cap_tex_n++;
    const auto* t = d->tex; const int W = (int)t->w, H = (int)t->h; if (W <= 0 || H <= 0 || W > 2048 || H > 2048) return;
    int step = 1; while (W / step > 512 || H / step > 512) step++;
    const int ow = W / step, oh = H / step; if (ow < 1 || oh < 1) return;
    std::vector<uint8_t> px((size_t)ow * oh * 3);
    const bool vqd = (t->pf[1] & 0x80) != 0; auto spr = [](uint32_t v) { uint32_t r = 0; for (int b = 0; b < 10; b++) r |= ((v >> b) & 1) << (2 * b); return r; };
    for (int oy = 0; oy < oh; oy++) for (int ox = 0; ox < ow; ox++) {
        const int x = ox * step, y = oy * step; uint16_t p;
        if (vqd) { const uint8_t* base = G + t->mem; uint32_t m = (spr(x >> 1) << 1) | spr(y >> 1); uint32_t idx = base[2048 + m]; p = *(const uint16_t*)(base + idx * 8 + (((x & 1) << 1) | (y & 1)) * 2); }
        else p = *(const uint16_t*)(G + t->mem + y * t->pitch + x * 2);
        int r, g, b, a = 255;
        if (t->pf[4] == 0xf800) { r = (p >> 11) * 255 / 31; g = ((p >> 5) & 63) * 255 / 63; b = (p & 31) * 255 / 31; }
        else if (t->pf[4] == 0xf00) { a = ((p >> 12) & 15) * 17; r = ((p >> 8) & 15) * 17; g = ((p >> 4) & 15) * 17; b = (p & 15) * 17; }
        else { a = (p >> 15) ? 255 : 0; r = ((p >> 10) & 31) * 255 / 31; g = ((p >> 5) & 31) * 255 / 31; b = (p & 31) * 255 / 31; }
        r = (r * a + 200 * (255 - a)) / 255; g = (g * a) / 255; b = (b * a + 200 * (255 - a)) / 255;     // transparent parts show as magenta
        uint8_t* o = &px[((size_t)oy * ow + ox) * 3]; o[0] = (uint8_t)b; o[1] = (uint8_t)g; o[2] = (uint8_t)r;
    }
    char nm[200]; snprintf(nm, sizeof nm, "logs/capture_%03d/tex_draw%03d.bmp", g_cap_n, ns); cap_bmp(nm, px.data(), ow, oh);
}
static void cap_draw(Dev* d, uint32_t type, uint32_t fvf, uint32_t n, const std::vector<CV>& cv, bool skipped) {
    if (!g_cap_f || g_cap_ns >= 900) return;
    const int ns = ++g_cap_ns;
    static const uint8_t pal[12][3] = { {255,60,60},{60,255,60},{80,120,255},{255,255,60},{60,255,255},{255,60,255},{255,160,40},{255,255,255},{170,90,255},{160,255,80},{255,140,190},{150,150,150} };
    static const char* pn[12] = { "red","green","blue","yellow","cyan","magenta","orange","white","purple","lime","pink","grey" };
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
    for (auto& v : cv) { x0 = std::min(x0, v.x); y0 = std::min(y0, v.y); x1 = std::max(x1, v.x); y1 = std::max(y1, v.y); u0 = std::min(u0, v.u); v0 = std::min(v0, v.v); u1 = std::max(u1, v.u); v1 = std::max(v1, v.v); }
    const RState& r = d->rs;
    fprintf(g_cap_f, "#%d %s type=%u fvf=%x n=%u box=(%.0f,%.0f)-(%.0f,%.0f) uv=(%.2f,%.2f)-(%.2f,%.2f) col0=%08x rhw0=%.4f colour=%s tex=", ns, skipped ? "[SKIPPED]" : (type >= 4 && type <= 6 ? "" : "[NOT DRAWN]"), type, fvf, n, x0, y0, x1, y1, u0, v0, u1, v1, n ? cv[0].col : 0u, n ? cv[0].w : 0.f, pn[(ns - 1) % 12]);
    if (d->tex) fprintf(g_cap_f, "%ux%u pf1=%x pf4=%x", d->tex->w, d->tex->h, d->tex->pf[1], d->tex->pf[4]); else fprintf(g_cap_f, "none");
    fprintf(g_cap_f, " | ablend=%d src=%d dst=%d atest=%d aref=%d afunc=%d z=%d zw=%d zf=%d cull=%d colorop=%d carg=%d,%d alphaop=%d aarg=%d,%d tfactor=%08x addr=%d\n",
            (int)r.ablend, (int)r.srcblend, (int)r.dstblend, (int)r.atest, (int)r.aref, (int)r.afunc, (int)r.zenable, (int)r.zwrite, (int)r.zfunc, (int)r.cull, (int)r.colorop, (int)r.colorarg1, (int)r.colorarg2, (int)r.alphaop, (int)r.alphaarg1, (int)r.alphaarg2, (unsigned)r.tfactor, (int)r.addr);
    cap_tex(d, ns);
    if (ns <= 400 && cv.size() >= 3 && type >= 4 && type <= 6) {         // wireframe of the draw into the overview, in its own colour
        const uint8_t* c = pal[(ns - 1) % 12];
        auto line = [&](float ax, float ay, float bx, float by) {
            if (!(fabsf(ax) < 6000 && fabsf(ay) < 6000 && fabsf(bx) < 6000 && fabsf(by) < 6000)) return;
            int steps = (int)std::max(fabsf(bx - ax), fabsf(by - ay)); if (steps > 4000) return; if (steps < 1) steps = 1;
            for (int i = 0; i <= steps; i++) { float t = (float)i / steps; int x = (int)(ax + (bx - ax) * t), y = (int)(ay + (by - ay) * t);
                if (x >= 0 && x < 640 && y >= 0 && y < 480) { uint8_t* p = &g_cap_over[((size_t)y * 640 + x) * 3]; p[0] = c[2]; p[1] = c[1]; p[2] = c[0]; } }
        };
        auto tri3 = [&](size_t a, size_t b, size_t e) { line(cv[a].x, cv[a].y, cv[b].x, cv[b].y); line(cv[b].x, cv[b].y, cv[e].x, cv[e].y); line(cv[e].x, cv[e].y, cv[a].x, cv[a].y); };
        if (type == 4) for (size_t i = 0; i + 2 < cv.size(); i += 3) tri3(i, i + 1, i + 2);
        else if (type == 5) for (size_t i = 0; i + 2 < cv.size(); i++) tri3(i, i + 1, i + 2);
        else for (size_t i = 1; i + 1 < cv.size(); i++) tri3(0, i, i + 1);
    }
}
static void draw_prim(Dev* d, uint32_t type, uint32_t fvf, uint32_t verts, const uint32_t* idx, uint32_t n) {
    if (!d || !d->rt) return;
    d->draws++; g_dbg_draws++;
    uint32_t stride = fvf_stride(fvf);
    static std::vector<CV> cv; cv.clear();
    auto get = [&](uint32_t i) { CV v; decode_vertex(d, fvf, verts + stride * (idx ? idx[i] : i), v); return v; };
    for (uint32_t i = 0; i < n; i++) cv.push_back(get(i));
    // The skull item: the game draws the frozen enemy as a half-bright grey additive ghost. We draw it as icy blue instead and leave out the loose arm piece (the shards come later).
    auto saved_rs = d->rs; bool ghost = false, skipdraw = false;
    if (fvf == 0x1c4 && n == 87 && d->rs.ablend && d->rs.srcblend == 5 && cv[0].col == 0xffffffffu && cv[0].u > 0.55f && cv[0].u < 0.78f && cv[0].v > 0.7f && cv[0].v < 0.86f) skipdraw = true;   // the loose arm piece
    if (fvf == 0x1c4 && d->rs.ablend && d->rs.srcblend == 2 && d->rs.dstblend == 2 && n >= 300 && cv[0].col == 0xff7f7f7fu) {
        ghost = true;
        d->rs.srcblend = 5; d->rs.dstblend = 6;
        for (auto& v : cv) v.col = 0xff5aa8ffu;
    }
    if (!skipdraw) switch (type) {
    case 4: for (uint32_t i = 0; i + 2 < n; i += 3) emit_tri(d, fvf, cv[i], cv[i + 1], cv[i + 2]); break;
    case 5: for (uint32_t i = 0; i + 2 < n; i++) { if (i & 1) emit_tri(d, fvf, cv[i + 1], cv[i], cv[i + 2]); else emit_tri(d, fvf, cv[i], cv[i + 1], cv[i + 2]); } break;
    case 6: for (uint32_t i = 1; i + 1 < n; i++) emit_tri(d, fvf, cv[0], cv[i], cv[i + 1]); break;
    default: break;                                    // points and lines are not drawn yet
    }
    if (ghost) d->rs = saved_rs;
    if (g_cap_arm.load() && g_flips > g_cap_arm_flip) { g_cap_arm = 0; cap_begin(); }
    if (g_cap_flip != ~0ull && g_flips != g_cap_flip) cap_finish();
    if (g_cap_flip == g_flips) cap_draw(d, type, fvf, n, cv, skipdraw);
}
struct PerfScope { std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now(); uint32_t n; PerfScope(uint32_t v) : n(v) {} ~PerfScope() { g_perf_draw_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); g_perf_draws++; g_perf_verts += n; } };
static void dev_DrawPrimitive(Cpu& c) { PerfScope ps(STACKARG(0)); draw_prim(g_dev, ARG(1), ARG(2), ARG(3), nullptr, STACKARG(0)); RET(0); }
static void dev_DrawIndexedPrimitive(Cpu& c) {
    uint32_t n = STACKARG(2), ip = STACKARG(1); std::vector<uint32_t> idx(n); PerfScope ps(n);
    for (uint32_t i = 0; i < n; i++) idx[i] = rd16(ip + 2 * i);
    draw_prim(g_dev, ARG(1), ARG(2), ARG(3), idx.data(), n); RET(0);
}
