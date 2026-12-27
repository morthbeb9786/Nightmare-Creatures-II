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
static std::map<uint32_t, Surf*> g_texh; static uint32_t g_texh_next = 0x100;
static void tex_GetHandle(Cpu& c) {
    Surf* s = surf_of(ARG(0)); uint32_t h = g_texh_next++; g_texh[h] = s; wr32(ARG(2), h);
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
    { static const bool rl = getenv("NMCII_RSLOG") != nullptr; static int n = 0; if (rl && g_flips > 1850 && n++ < 80) fprintf(stderr, "[rs] flip %llu RS %u = %x\n", (unsigned long long)g_flips, st, v); }
    switch (st) {
    case 1: { auto it = g_texh.find(v); d->tex = it == g_texh.end() ? nullptr : it->second; break; }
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
    if (ARG(1) == 0) d->tex = ARG(2) ? surf_of(ARG(2)) : nullptr;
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
    { static const bool cl = getenv("NMCII_CLEARLOG") != nullptr; static int k = 0; if (cl && g_flips > 1850 && k++ < 40) fprintf(stderr, "[clear] flip %llu n=%u flags=%x color=%08x z=%f zfunc=%d zen=%d zwrite=%d depth=%s\n", (unsigned long long)g_flips, n, flags, color, z, d->rs.zfunc, d->rs.zenable, d->rs.zwrite, make_target(d).depth ? "yes" : "NO"); }
    d->rs.zinv = true; d->rs.rhwdepth = true; z = 0.f;      // depth is 1/w based: larger is nearer, cleared to 0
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
            if (getenv("NMCII_DCYLOG")) { static int n = 0; if (n++ < 8) fprintf(stderr, "[dcy] tri (%.1f,%.1f) uv(%.3f,%.3f) (%.1f,%.1f) uv(%.3f,%.3f) (%.1f,%.1f) uv(%.3f,%.3f)\n", a.x, a.y, a.u, a.v, b.x, b.y, b.u, b.v, c3.x, c3.y, c3.u, c3.v); }
        }
    }
    if (!txp && !has_gts && d->tex) {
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
// F12 also saves, for every draw of the frame that follows, the part of the texture that draw samples (alpha shown against magenta)
// into screenshots/shot_NNN_draws/dNN.bmp, so a model that draws wrongly can be matched to its texture by eye.
static void shot_dump_draw(Dev* d, const std::vector<CV>& cv, int ns, float& u0, float& v0, float& u1, float& v1) {
    u0 = v0 = 1e9f; u1 = v1 = -1e9f; for (auto& v : cv) { u0 = std::min(u0, v.u); v0 = std::min(v0, v.v); u1 = std::max(u1, v.u); v1 = std::max(v1, v.v); }
    if (!d->tex || cv.empty() || ns > 60) return;
    const auto* t = d->tex; const int W = (int)t->w, H = (int)t->h; if (W <= 0 || H <= 0 || W > 2048 || H > 2048) return;
    int cx0 = 0, cy0 = 0, cx1 = W, cy1 = H;
    if (u0 >= -0.01f && u1 <= 1.01f && v0 >= -0.01f && v1 <= 1.01f) { cx0 = std::max(0, (int)floorf(u0 * W)); cx1 = std::min(W, (int)ceilf(u1 * W) + 1); cy0 = std::max(0, (int)floorf(v0 * H)); cy1 = std::min(H, (int)ceilf(v1 * H) + 1); }
    if (cx1 <= cx0 || cy1 <= cy0) return;
    const int cw = cx1 - cx0, ch = cy1 - cy0; int step = 1; while (cw / step > 512 || ch / step > 512) step++;
    const int ow = cw / step, oh = ch / step; if (ow < 1 || oh < 1) return;
    static int made = -1; if (made != (int)g_shot_n) { made = (int)g_shot_n; char cmd[160]; snprintf(cmd, sizeof cmd, "mkdir screenshots\\shot_%03d_draws 2>nul", (int)g_shot_n); system(cmd); }
    char nm[160]; snprintf(nm, sizeof nm, "screenshots/shot_%03d_draws/d%02d.bmp", (int)g_shot_n, ns); FILE* f = fopen(nm, "wb"); if (!f) return;
    const int rowb = (ow * 3 + 3) & ~3; uint32_t size = 54 + rowb * oh; uint8_t hd[54] = { 'B', 'M' }; memcpy(hd + 2, &size, 4); uint32_t off = 54; memcpy(hd + 10, &off, 4); uint32_t ih = 40; memcpy(hd + 14, &ih, 4);
    int32_t BW = ow, BH = oh; memcpy(hd + 18, &BW, 4); memcpy(hd + 22, &BH, 4); hd[26] = 1; hd[28] = 24; fwrite(hd, 1, 54, f);
    const bool vqd = (t->pf[1] & 0x80) != 0; auto spr = [](uint32_t v) { uint32_t r = 0; for (int b = 0; b < 10; b++) r |= ((v >> b) & 1) << (2 * b); return r; };
    std::vector<uint8_t> row(rowb);
    for (int oy = oh - 1; oy >= 0; oy--) {
        memset(row.data(), 0, rowb);
        for (int ox = 0; ox < ow; ox++) {
            const int x = cx0 + ox * step, y = cy0 + oy * step; uint16_t p;
            if (vqd) { const uint8_t* base = G + t->mem; uint32_t m = (spr(x >> 1) << 1) | spr(y >> 1); uint32_t idx = base[2048 + m]; p = *(const uint16_t*)(base + idx * 8 + (((x & 1) << 1) | (y & 1)) * 2); }
            else p = *(const uint16_t*)(G + t->mem + y * t->pitch + x * 2);
            int r, g, b, a = 255;
            if (t->pf[4] == 0xf800) { r = (p >> 11) * 255 / 31; g = ((p >> 5) & 63) * 255 / 63; b = (p & 31) * 255 / 31; }
            else if (t->pf[4] == 0xf00) { a = ((p >> 12) & 15) * 17; r = ((p >> 8) & 15) * 17; g = ((p >> 4) & 15) * 17; b = (p & 15) * 17; }
            else { a = (p >> 15) ? 255 : 0; r = ((p >> 10) & 31) * 255 / 31; g = ((p >> 5) & 31) * 255 / 31; b = (p & 31) * 255 / 31; }
            r = (r * a + 200 * (255 - a)) / 255; g = (g * a) / 255; b = (b * a + 200 * (255 - a)) / 255;
            row[ox * 3] = (uint8_t)b; row[ox * 3 + 1] = (uint8_t)g; row[ox * 3 + 2] = (uint8_t)r;
        }
        fwrite(row.data(), 1, rowb, f);
    }
    fclose(f);
}
// F12 geometry view: for every draw of the frame after the screenshot, a wireframe of the triangles it covers (shot_NNN_draws/gNN.bmp, half size),
// plus one overview (shot_NNN_draws/overview.bmp) with every draw in its own colour, so a model that draws only in part shows up at once.
static void shot_geo(const std::vector<CV>& cv, uint32_t type, int ns, uint32_t vb, const uint32_t* idx, uint32_t n) {
    if (ns > 60 || cv.size() < 3) return;
    static int made = -1; static uint64_t lastf = ~0ull; static std::vector<uint8_t> over;
    if (made != (int)g_shot_n) { made = (int)g_shot_n; char cmd[160]; snprintf(cmd, sizeof cmd, "mkdir screenshots\\shot_%03d_draws 2>nul", (int)g_shot_n); system(cmd); }
    if (g_flips != lastf) { lastf = g_flips; over.assign(640 * 480 * 3, 0); }
    static const uint8_t pal[12][3] = { {255,60,60},{60,255,60},{80,120,255},{255,255,60},{60,255,255},{255,60,255},{255,160,40},{255,255,255},{170,90,255},{160,255,80},{255,140,190},{150,150,150} };
    static const char* pn[12] = { "red","green","blue","yellow","cyan","magenta","orange","white","purple","lime","pink","grey" };
    const uint8_t* c = pal[(ns - 1) % 12];
    std::vector<uint8_t> one(320 * 240 * 3, 0);
    auto line = [&](float ax, float ay, float bx, float by) {
        if (!(fabsf(ax) < 6000 && fabsf(ay) < 6000 && fabsf(bx) < 6000 && fabsf(by) < 6000)) return;
        int steps = (int)std::max(fabsf(bx - ax), fabsf(by - ay)); if (steps > 4000) return; if (steps < 1) steps = 1;
        for (int i = 0; i <= steps; i++) {
            float t = (float)i / steps; int x = (int)(ax + (bx - ax) * t), y = (int)(ay + (by - ay) * t);
            if (x >= 0 && x < 640 && y >= 0 && y < 480) { uint8_t* p = &over[(y * 640 + x) * 3]; p[0] = c[2]; p[1] = c[1]; p[2] = c[0]; }
            int hx = x / 2, hy = y / 2; if (hx >= 0 && hx < 320 && hy >= 0 && hy < 240) { uint8_t* p = &one[(hy * 320 + hx) * 3]; p[0] = 255; p[1] = 255; p[2] = 255; }
        }
    };
    uint32_t tris = 0, imin = 0xffffffffu, imax = 0;
    auto tri3 = [&](size_t a, size_t b, size_t e) { line(cv[a].x, cv[a].y, cv[b].x, cv[b].y); line(cv[b].x, cv[b].y, cv[e].x, cv[e].y); line(cv[e].x, cv[e].y, cv[a].x, cv[a].y); tris++; };
    if (type == 4) for (size_t i = 0; i + 2 < cv.size(); i += 3) tri3(i, i + 1, i + 2);
    else if (type == 5) for (size_t i = 0; i + 2 < cv.size(); i++) tri3(i, i + 1, i + 2);
    else if (type == 6) for (size_t i = 1; i + 1 < cv.size(); i++) tri3(0, i, i + 1);
    if (idx) for (uint32_t i = 0; i < n; i++) { imin = std::min(imin, idx[i]); imax = std::max(imax, idx[i]); }
    auto wr = [&](const char* nm, const std::vector<uint8_t>& px, int W, int H) {
        FILE* f = fopen(nm, "wb"); if (!f) return; uint32_t size = 54 + W * H * 3; uint8_t hd[54] = { 'B', 'M' }; memcpy(hd + 2, &size, 4); uint32_t off = 54; memcpy(hd + 10, &off, 4); uint32_t ih = 40; memcpy(hd + 14, &ih, 4);
        int32_t BW = W, BH = H; memcpy(hd + 18, &BW, 4); memcpy(hd + 22, &BH, 4); hd[26] = 1; hd[28] = 24; fwrite(hd, 1, 54, f);
        for (int y = H - 1; y >= 0; y--) fwrite(&px[y * W * 3], 1, W * 3, f);          // W*3 is a multiple of 4 for 640 and 320
        fclose(f);
    };
    char nm[160]; snprintf(nm, sizeof nm, "screenshots/shot_%03d_draws/g%02d.bmp", (int)g_shot_n, ns); wr(nm, one, 320, 240);
    snprintf(nm, sizeof nm, "screenshots/shot_%03d_draws/overview.bmp", (int)g_shot_n); wr(nm, over, 640, 480);
    fprintf(stderr, "[shotgeo] #%d colour=%s vb=%x tris=%u idx=%u..%u\n", ns, pn[(ns - 1) % 12], vb, tris, imin == 0xffffffffu ? 0 : imin, imax);
}
bool ghost_key_pressed();   // F6, defined in display.cpp
static void draw_prim(Dev* d, uint32_t type, uint32_t fvf, uint32_t verts, const uint32_t* idx, uint32_t n) {
    if (!d || !d->rt) return;
    d->draws++; g_dbg_draws++;
    uint32_t stride = fvf_stride(fvf);
    static std::vector<CV> cv; cv.clear();
    auto get = [&](uint32_t i) { CV v; decode_vertex(d, fvf, verts + stride * (idx ? idx[i] : i), v); return v; };
    for (uint32_t i = 0; i < n; i++) cv.push_back(get(i));
    // TEST: the skull's "frozen" enemy is drawn by the game as a half-bright grey additive ghost. F6 cycles other looks for that one draw
    // (5 = the starting style; 0 = as the game asks, 1 = twice as bright, 2 = ice blue additive, 3 = solid body with an ice-blue tint, 4 = twice as bright with the depth test off, 5 = draw nothing: mist, then shards).
    // TIMELINE: one short line per frame for the enemy model (the 1761 / 1674 vertex draws), so its distance can be followed through the skull effect
    if (fvf == 0x1c4 && (n == 1761 || n == 1674) && cv[0].w > 0) { static uint64_t lastf = ~0ull; static int lines = 0; if (g_flips != lastf && lines < 8000) { lastf = g_flips; lines++;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; for (auto& v : cv) { if (v.w > 0) { x0 = std::min(x0, v.x); y0 = std::min(y0, v.y); x1 = std::max(x1, v.x); y1 = std::max(y1, v.y); } }
        fprintf(stderr, "[enemy] flip %llu n=%u box=(%.0f,%.0f)-(%.0f,%.0f) rhw0=%.3f col0=%08x\n", (unsigned long long)g_flips, n, x0, y0, x1, y1, cv[0].w, cv[0].col); } }
    static int ghost_style = getenv("NMCII_GHOST") ? atoi(getenv("NMCII_GHOST")) : 6; auto saved_rs = d->rs; bool ghost = false, skipdraw = false;
    if ((ghost_style == 5 || ghost_style >= 6) && fvf == 0x1c4 && n == 87 && d->rs.ablend && d->rs.srcblend == 5 && cv[0].col == 0xffffffffu && cv[0].u > 0.55f && cv[0].u < 0.78f && cv[0].v > 0.7f && cv[0].v < 0.86f) skipdraw = true;   // the loose arm piece
    if (fvf == 0x1c4 && d->rs.ablend && d->rs.srcblend == 2 && d->rs.dstblend == 2 && n >= 300 && cv[0].col == 0xff7f7f7fu) {
        ghost = true;
        if (ghost_key_pressed()) { ghost_style = (ghost_style + 1) % 8; fprintf(stderr, "[ghost] style %d\n", ghost_style); }
        uint32_t nc = 0xff7f7f7fu;
        switch (ghost_style) { case 1: nc = 0xffffffffu; break; case 2: nc = 0xff6098ffu; break; case 3: nc = 0xffa0c8ffu; d->rs.srcblend = 5; d->rs.dstblend = 6; break; case 4: nc = 0xffffffffu; d->rs.zenable = false; break; case 5: skipdraw = true; break; case 6: nc = 0xff5aa8ffu; d->rs.srcblend = 5; d->rs.dstblend = 6; break; case 7: nc = 0xff90d0ffu; d->rs.srcblend = 5; d->rs.dstblend = 6; break; default: break; }
        if (ghost_style) for (auto& v : cv) v.col = nc;
    }
    if (!skipdraw) switch (type) {
    case 4: for (uint32_t i = 0; i + 2 < n; i += 3) emit_tri(d, fvf, cv[i], cv[i + 1], cv[i + 2]); break;
    case 5: for (uint32_t i = 0; i + 2 < n; i++) { if (i & 1) emit_tri(d, fvf, cv[i + 1], cv[i], cv[i + 2]); else emit_tri(d, fvf, cv[i], cv[i + 1], cv[i + 2]); } break;
    case 6: for (uint32_t i = 1; i + 1 < n; i++) emit_tri(d, fvf, cv[0], cv[i], cv[i + 1]); break;
    default: break;                                    // points and lines are not drawn yet
    }
    if (ghost) d->rs = saved_rs;
    if (g_shotlog == 2) {      // the frame after an F12 screenshot: list every draw with its blend state and screen box
        static int ns = 0; static uint64_t lastf = ~0ull; if (g_flips != lastf) { lastf = g_flips; ns = 0; fprintf(stderr, "[shotlog] ---- draws of flip %llu ----\n", (unsigned long long)g_flips); }
        if (ns++ < 700) {
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; for (auto& v : cv) { x0 = std::min(x0, v.x); y0 = std::min(y0, v.y); x1 = std::max(x1, v.x); y1 = std::max(y1, v.y); }
            float su0, sv0, su1, sv1; shot_dump_draw(d, cv, ns, su0, sv0, su1, sv1);
            shot_geo(cv, type, ns, verts, idx, n);
            fprintf(stderr, "[shotlog] #%d type=%u fvf=%x n=%u box=(%.0f,%.0f)-(%.0f,%.0f) uv=(%.2f,%.2f)-(%.2f,%.2f) col0=%08x tex=", ns, type, fvf, n, x0, y0, x1, y1, su0, sv0, su1, sv1, n ? cv[0].col : 0u);
            if (d->tex) fprintf(stderr, "%ux%u/pf%x/%x", d->tex->w, d->tex->h, d->tex->pf[1], d->tex->pf[4]); else fprintf(stderr, "none");
            fprintf(stderr, " ablend=%d src=%d dst=%d atest=%d aref=%d afunc=%d z=%d zw=%d zf=%d colorop=%d alphaop=%d cull=%d\n", d->rs.ablend, d->rs.srcblend, d->rs.dstblend, d->rs.atest, d->rs.aref, d->rs.afunc, d->rs.zenable, d->rs.zwrite, d->rs.zfunc, d->rs.colorop, d->rs.alphaop, d->rs.cull);
        }
    }
    { static const long from = getenv("NMCII_DRAWLOG_FROM") ? atol(getenv("NMCII_DRAWLOG_FROM")) : -1; static int left = 400;
      static uint64_t lf = ~0ull; static int pc = 0; if (g_flips != lf) { lf = g_flips; pc = 0; }
      if (from >= 0 && (long)g_flips >= from && g_flips % 50 == 0 && pc < 150 && left > 0) { pc++;
        fprintf(stderr, "[drawlog] flip %llu type=%u fvf=%x n=%u tex=%s z=%d zw=%d ab=%d cull=%d vp=%d,%d,%d,%d", (unsigned long long)g_flips, type, fvf, n, d->tex ? "yes" : "no", d->rs.zenable, d->rs.zwrite, d->rs.ablend, d->rs.cull, d->vx, d->vy, d->vw, d->vh);
        if (n) fprintf(stderr, " v0=(%.2f %.2f %.2f %.3f) col=%08x uv=(%.2f %.2f)", cv[0].x, cv[0].y, cv[0].z, cv[0].w, cv[0].col, cv[0].u, cv[0].v);
        if (d->tex && getenv("NMCII_TEXDUMP")) { static std::set<const void*> done; if (done.insert(d->tex).second && done.size() <= 14) { char nm[600]; const char* dd = getenv("NMCII_DUMP_DIR"); snprintf(nm, sizeof nm, "%s/tex_%zu.ppm", dd ? dd : ".", done.size()); FILE* f = fopen(nm, "wb"); if (f) { fprintf(f, "P6\n%u %u\n255\n", d->tex->w, d->tex->h);
            bool vqd = (d->tex->pf[1] & 0x80) != 0; auto spr = [](uint32_t v) { uint32_t r = 0; for (int b = 0; b < 10; b++) r |= ((v >> b) & 1) << (2 * b); return r; };
            for (uint32_t y = 0; y < d->tex->h; y++) for (uint32_t x = 0; x < d->tex->w; x++) { uint16_t p; if (vqd) { const uint8_t* base = G + d->tex->mem; uint32_t m = (spr(x >> 1) << 1) | spr(y >> 1); uint32_t idx = base[2048 + m]; p = *(const uint16_t*)(base + idx * 8 + (((x & 1) << 1) | (y & 1)) * 2); } else p = *(uint16_t*)(G + d->tex->mem + y * d->tex->pitch + x * 2); uint8_t rgb[3];
                if (d->tex->pf[4] == 0xf800) { rgb[0] = (p >> 11) * 255 / 31; rgb[1] = ((p >> 5) & 63) * 255 / 63; rgb[2] = (p & 31) * 255 / 31; } else if (d->tex->pf[4] == 0xf00) { rgb[0] = ((p >> 8) & 15) * 17; rgb[1] = ((p >> 4) & 15) * 17; rgb[2] = (p & 15) * 17; } else { rgb[0] = ((p >> 10) & 31) * 255 / 31; rgb[1] = ((p >> 5) & 31) * 255 / 31; rgb[2] = (p & 31) * 255 / 31; }
                fwrite(rgb, 1, 3, f); } fclose(f); fprintf(stderr, "[texdump] wrote %s\n", nm); } } }
        if (d->tex) { size_t nz = 0, tot = (size_t)d->tex->pitch * d->tex->h; const uint8_t* q = G + d->tex->mem; for (size_t i = 0; i < tot; i++) nz += q[i] != 0;
            fprintf(stderr, " TEX %ux%u pf=%x/%u masks=%x,%x,%x,%x nonzero=%zu/%zu", d->tex->w, d->tex->h, d->tex->pf[1], d->tex->pf[3], d->tex->pf[4], d->tex->pf[5], d->tex->pf[6], d->tex->pf[7], nz, tot); }
        fprintf(stderr, "\n");
        if (n == 4 && type == 6) for (uint32_t i = 0; i < 4; i++) fprintf(stderr, "   q%u: x=%.2f y=%.2f z=%.3f w=%.3f col=%08x uv=%.3f,%.3f\n", i, cv[i].x, cv[i].y, cv[i].z, cv[i].w, cv[i].col, cv[i].u, cv[i].v);
        if (!(fvf & 4) && left > 50) { for (int t = 0; t < 3; t++) { fprintf(stderr, "   M%d:", t); for (int i = 0; i < 16; i++) fprintf(stderr, " %.3f", d->M[t][i]); fprintf(stderr, "\n"); } }
      } }
    if (d->draws <= 12 || d->draws % 2000 == 0) {
        fprintf(stderr, "[d3d] draw #%llu type=%u fvf=%x n=%u tex=%s zen=%d ab=%d cull=%d", (unsigned long long)d->draws, type, fvf, n, d->tex ? "yes" : "no", d->rs.zenable, d->rs.ablend, d->rs.cull);
        if (n) fprintf(stderr, " v0=(%.1f %.1f %.2f %.3f) col=%08x uv=(%.2f %.2f)", cv[0].x, cv[0].y, cv[0].z, cv[0].w, cv[0].col, cv[0].u, cv[0].v);
        fprintf(stderr, "\n");
        if (d->draws <= 3) for (uint32_t i = 0; i < n && i < 4; i++) fprintf(stderr, "    v%u: x=%.1f y=%.1f z=%.3f rhw=%.3f col=%08x spec=%08x u=%.3f v=%.3f\n", i, cv[i].x, cv[i].y, cv[i].z, cv[i].w, cv[i].col, cv[i].spec, cv[i].u, cv[i].v);
    }
}
struct PerfScope { std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now(); uint32_t n; PerfScope(uint32_t v) : n(v) {} ~PerfScope() { g_perf_draw_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); g_perf_draws++; g_perf_verts += n; } };
static void dev_DrawPrimitive(Cpu& c) { PerfScope ps(STACKARG(0)); draw_prim(g_dev, ARG(1), ARG(2), ARG(3), nullptr, STACKARG(0)); RET(0); }
static void dev_DrawIndexedPrimitive(Cpu& c) {
    uint32_t n = STACKARG(2), ip = STACKARG(1); std::vector<uint32_t> idx(n); PerfScope ps(n);
    for (uint32_t i = 0; i < n; i++) idx[i] = rd16(ip + 2 * i);
    draw_prim(g_dev, ARG(1), ARG(2), ARG(3), idx.data(), n); RET(0);
}
