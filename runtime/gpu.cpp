// gpu.cpp: Direct3D 11 output for the recompiled game. Our own code.
//  - display.cfg settings
//  - the presenter: scales a finished picture to the window with black bars (software frames or GPU frames)
//  - the GPU renderer: the Direct3D emulation hands over screen space triangles (already transformed and clipped by the
//    emulation, exactly as the software rasteriser gets them); they are drawn here at a high resolution with MSAA and
//    anisotropic filtering, then resolved and shown.
#include "gpu.h"
#include "rtex.h"
#include "post_shaders.inc"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <mutex>
#include <algorithm>

// ---------------------------------------------------------------------------------------------------------------------
// display.cfg
// ---------------------------------------------------------------------------------------------------------------------
static DispCfg g_c; static bool g_c_loaded = false;
const DispCfg& display_cfg() {
    if (g_c_loaded) return g_c;
    g_c_loaded = true;
    FILE* f = fopen("display.cfg", "r");
    if (!f) { fprintf(stderr, "[display] no display.cfg, using defaults\n"); return g_c; }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == ';') continue;
        char k[64]; int v; if (sscanf(line, " %63[^= ] = %d", k, &v) != 2) continue;
        if (!strcmp(k, "fullscreen")) g_c.fullscreen = v; else if (!strcmp(k, "window_height")) g_c.win_h = v;
        else if (!strcmp(k, "filter")) g_c.filter = v; else if (!strcmp(k, "vsync")) g_c.vsync = v; else if (!strcmp(k, "gpu_present")) g_c.gpu_present = v;
        else if (!strcmp(k, "renderer")) g_c.renderer = v; else if (!strcmp(k, "render_height")) g_c.render_h = v; else if (!strcmp(k, "msaa")) g_c.msaa = v;
        else if (!strcmp(k, "anisotropy")) g_c.aniso = v; else if (!strcmp(k, "texture_filter")) g_c.tex_filter = v; else if (!strcmp(k, "mipmaps")) g_c.mipmaps = v;
        else if (!strcmp(k, "fps_limit")) g_c.fps_limit = v; else if (!strcmp(k, "logic_hz")) g_c.logic_hz = v; else if (!strcmp(k, "fps_movie")) g_c.fps_movie = v; else if (!strcmp(k, "depth_mode")) g_c.depth_mode = v; else if (!strcmp(k, "debug_view")) g_c.debug_view = v;
        else if (!strcmp(k, "volume")) g_c.volume = v; else if (!strcmp(k, "rumble")) g_c.rumble = v; else if (!strcmp(k, "upscaler")) g_c.upscaler = v; else if (!strcmp(k, "sharpness")) g_c.sharpness = v;
    }
    fclose(f);
    g_c.win_h = std::min(4320, std::max(240, g_c.win_h)); g_c.render_h = std::min(4320, std::max(240, g_c.render_h));
    g_c.fps_limit = std::min(240, std::max(10, g_c.fps_limit)); if (g_c.logic_hz < 0 || g_c.logic_hz >= g_c.fps_limit) g_c.logic_hz = 0; if (g_c.fps_movie <= 0) g_c.fps_movie = g_c.fps_limit; g_c.fps_movie = std::min(240, std::max(10, g_c.fps_movie));
    g_c.volume = std::min(100, std::max(0, g_c.volume)); g_c.rumble = std::min(2, std::max(0, g_c.rumble)); g_c.sharpness = std::min(10, std::max(0, g_c.sharpness)); g_c.upscaler = g_c.upscaler ? 1 : 0;
    g_c.aniso = std::min(16, std::max(1, g_c.aniso)); if (g_c.msaa != 2 && g_c.msaa != 4 && g_c.msaa != 8) g_c.msaa = 1;
    fprintf(stderr, "[display] display.cfg: window_height=%d fullscreen=%d filter=%d vsync=%d gpu_present=%d renderer=%d render_height=%d msaa=%d anisotropy=%d texture_filter=%d mipmaps=%d depth_mode=%d debug_view=%d fps_limit=%d logic_hz=%d fps_movie=%d upscaler=%d sharpness=%d\n",
        g_c.win_h, g_c.fullscreen, g_c.filter, g_c.vsync, g_c.gpu_present, g_c.renderer, g_c.render_h, g_c.msaa, g_c.aniso, g_c.tex_filter, g_c.mipmaps, g_c.depth_mode, g_c.debug_view, g_c.fps_limit, g_c.logic_hz, g_c.fps_movie, g_c.upscaler, g_c.sharpness);
    return g_c;
}
DispCfg& display_cfg_mut() { display_cfg(); return g_c; }
// write the settings back: lines that hold a known key get the new value, comments and unknown lines stay, missing keys are added
bool display_cfg_save() {
    const DispCfg& d = display_cfg();
    struct KV { const char* k; int v; } kv[] = { {"window_height", d.win_h}, {"fullscreen", d.fullscreen}, {"filter", d.filter}, {"vsync", d.vsync}, {"gpu_present", d.gpu_present}, {"renderer", d.renderer},
        {"render_height", d.render_h}, {"msaa", d.msaa}, {"anisotropy", d.aniso}, {"texture_filter", d.tex_filter}, {"mipmaps", d.mipmaps}, {"depth_mode", d.depth_mode}, {"debug_view", d.debug_view},
        {"fps_limit", d.fps_limit}, {"fps_movie", d.fps_movie}, {"logic_hz", d.logic_hz}, {"upscaler", d.upscaler}, {"sharpness", d.sharpness}, {"rumble", d.rumble}, {"volume", d.volume} };
    const int N = (int)(sizeof kv / sizeof kv[0]);
    std::vector<std::string> lines; bool done[32] = {};
    if (FILE* f = fopen("display.cfg", "rb")) {
        std::string cur; int ch;
        while ((ch = fgetc(f)) != EOF) { if (ch == '\n') { lines.push_back(cur); cur.clear(); } else if (ch != '\r') cur.push_back((char)ch); }
        if (!cur.empty()) lines.push_back(cur);
        fclose(f);
    }
    for (std::string& ln : lines) {
        if (ln.empty() || ln[0] == '#' || ln[0] == ';') continue;
        char k[64]; if (sscanf(ln.c_str(), " %63[^= ]", k) != 1) continue;
        for (int i = 0; i < N; i++) if (!strcmp(k, kv[i].k)) { char b[96]; snprintf(b, sizeof b, "%s=%d", kv[i].k, kv[i].v); ln = b; done[i] = true; }
    }
    for (int i = 0; i < N; i++) if (!done[i]) { char b[96]; snprintf(b, sizeof b, "%s=%d", kv[i].k, kv[i].v); lines.push_back(b); }
    FILE* f = fopen("display.cfg", "wb");
    if (!f) { fprintf(stderr, "[display] cannot write display.cfg\n"); return false; }
    for (const std::string& ln : lines) { fwrite(ln.data(), 1, ln.size(), f); fwrite("\r\n", 1, 2, f); }
    fclose(f); return true;
}

#ifndef _WIN32
// ---- no Direct3D 11 here: the software renderer does everything ----
bool gpu_render_active() { return false; }
void gpu_set_logical(int, int) {}
void gpu_tri(const GpuState&, const GpuTexSrc*, const GpuVert*, int, int, int, int) {}
void gpu_clear(bool, bool, uint32_t, int, int, int, int) {}
void gpu_end_frame() {}
void gpu_forget_texture(const void*) {}
bool gpu_save_screenshot(const char*) { return false; }
const char* gpu_describe() { return "software renderer"; }
bool gpu_present_ready() { return false; }
void gpu_present_software(const uint32_t*, int, int, void*) {}
bool gpu_window_init(void*) { return false; }
void gpu_note_resize() {}
void gpu_repaint() {}
void gpu_apply_settings() {}
void gpu_set_overlay(const uint32_t*, int, int, int, int, float) {}
void gpu_client_size(int& w, int& h) { w = h = 0; }
void gpu_present_again() {}
bool gpu_overlay_available() { return false; }
#else

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

template <class T> static void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
extern void display_ensure_window();           // display.cpp: create the window (and with it the device) now

typedef HRESULT (WINAPI *PFN_COMPILE)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

struct Dx {
    ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr; IDXGISwapChain* sc = nullptr; ID3D11RenderTargetView* bb_rtv = nullptr;
    int bw = 0, bh = 0; HWND hwnd = nullptr; PFN_COMPILE compile = nullptr; bool ok = false;
    // presenter
    ID3D11VertexShader* pvs = nullptr; ID3D11PixelShader* pps = nullptr; ID3D11SamplerState* sp_point = nullptr; ID3D11SamplerState* sp_lin = nullptr; ID3D11Buffer* pcb = nullptr;
    ID3D11Texture2D* swtex = nullptr; ID3D11ShaderResourceView* swsrv = nullptr; int sw_w = 0, sw_h = 0;   // software frame texture
    // post passes: upscaler, sharpener, menu overlay (post_ok false = not available, the plain presenter is used and the menu is off)
    bool post_ok = false; ID3D11PixelShader *ps_easu = nullptr, *ps_cas = nullptr, *ps_dim = nullptr, *ps_ovl = nullptr; ID3D11VertexShader* post_vs = nullptr; ID3D11Buffer* post_cb = nullptr;
    ID3D11BlendState* bs_premul = nullptr;
    ID3D11Texture2D* mid = nullptr; ID3D11ShaderResourceView* mid_srv = nullptr; ID3D11RenderTargetView* mid_rtv = nullptr; int mid_w = 0, mid_h = 0;   // picture at the final size between the two passes
    ID3D11Texture2D* ov = nullptr; ID3D11ShaderResourceView* ov_srv = nullptr; int ov_w = 0, ov_h = 0;   // the menu picture
    bool ov_on = false; int ov_x = 0, ov_y = 0; float ov_dim = 0.f;
};
static Dx dx;
static std::mutex g_mu;                        // everything that touches dx.ctx / dx.sc
static volatile LONG g_resized = 0;

// ---------------------------------------------------------------------------------------------------------------------
// presenter
// ---------------------------------------------------------------------------------------------------------------------
static const char* kPresentShader =
    "cbuffer C : register(b0) { float4 p; };\n"
    "struct VO { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "VO vs(uint id : SV_VertexID) { VO o; float2 uv = float2((id << 1) & 2, id & 2); o.uv = uv; o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); return o; }\n"
    "Texture2D t : register(t0); SamplerState s : register(s0);\n"
    "float4 ps(VO i) : SV_Target {\n"
    "  float2 uv = i.uv;\n"
    "  if (p.z > 1.5) { float2 px = uv * p.xy; float2 f = floor(px); float2 fr = px - f; fr = clamp((fr - 0.5) * p.w + 0.5, 0.0, 1.0); uv = (f + fr) / p.xy; }\n"
    "  return float4(t.Sample(s, uv).rgb, 1);\n"
    "}\n";

static bool make_bb_rtv() {
    rel(dx.bb_rtv); ID3D11Texture2D* bb = nullptr;
    if (FAILED(dx.sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb))) return false;
    HRESULT hr = dx.dev->CreateRenderTargetView(bb, nullptr, &dx.bb_rtv); rel(bb);
    return SUCCEEDED(hr);
}
bool gpu_window_init(void* hwv) {
    HWND hw = (HWND)hwv; dx.hwnd = hw;
    HMODULE d3d = LoadLibraryA("d3d11.dll"), cmp = LoadLibraryA("d3dcompiler_47.dll");
    if (!d3d || !cmp) { fprintf(stderr, "[gpu] d3d11.dll or d3dcompiler_47.dll missing, using the plain window\n"); return false; }
    PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN create = (PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN)(void*)GetProcAddress(d3d, "D3D11CreateDeviceAndSwapChain");
    dx.compile = (PFN_COMPILE)(void*)GetProcAddress(cmp, "D3DCompile");
    if (!create || !dx.compile) { fprintf(stderr, "[gpu] D3D11 entry points missing\n"); return false; }
    RECT rc; GetClientRect(hw, &rc);
    DXGI_SWAP_CHAIN_DESC sd = {}; sd.BufferDesc.Width = rc.right > 0 ? rc.right : 640; sd.BufferDesc.Height = rc.bottom > 0 ? rc.bottom : 480;
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 1;
    sd.OutputWindow = hw; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    D3D_FEATURE_LEVEL got;
    HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &dx.sc, &dx.dev, &got, &dx.ctx);
    if (FAILED(hr)) { fprintf(stderr, "[gpu] D3D11CreateDeviceAndSwapChain failed: %08lx\n", (unsigned long)hr); return false; }
    fprintf(stderr, "[gpu] Direct3D 11 device created, feature level %x\n", (unsigned)got);
    { IDXGIDevice* dd = nullptr; IDXGIAdapter* ad = nullptr; IDXGIFactory* fac = nullptr;
      if (SUCCEEDED(dx.dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dd)) && SUCCEEDED(dd->GetAdapter(&ad))) {
          DXGI_ADAPTER_DESC adc; if (SUCCEEDED(ad->GetDesc(&adc))) { char nm[128]; WideCharToMultiByte(CP_ACP, 0, adc.Description, -1, nm, sizeof nm, nullptr, nullptr); fprintf(stderr, "[gpu] adapter: %s\n", nm); }
          if (SUCCEEDED(ad->GetParent(__uuidof(IDXGIFactory), (void**)&fac))) { fac->MakeWindowAssociation(hw, DXGI_MWA_NO_ALT_ENTER); rel(fac); } }
      rel(ad); rel(dd); }
    dx.bw = (int)sd.BufferDesc.Width; dx.bh = (int)sd.BufferDesc.Height;
    if (!make_bb_rtv()) { fprintf(stderr, "[gpu] could not create the render target\n"); return false; }
    ID3DBlob *vb = nullptr, *pb = nullptr, *er = nullptr;
    hr = dx.compile(kPresentShader, strlen(kPresentShader), "present", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vb, &er);
    if (FAILED(hr)) { fprintf(stderr, "[gpu] vertex shader: %s\n", er ? (const char*)er->GetBufferPointer() : "?"); rel(er); return false; }
    hr = dx.compile(kPresentShader, strlen(kPresentShader), "present", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &pb, &er);
    if (FAILED(hr)) { fprintf(stderr, "[gpu] pixel shader: %s\n", er ? (const char*)er->GetBufferPointer() : "?"); rel(er); rel(vb); return false; }
    hr = dx.dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &dx.pvs);
    if (SUCCEEDED(hr)) hr = dx.dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &dx.pps);
    rel(vb); rel(pb); if (FAILED(hr)) { fprintf(stderr, "[gpu] shader creation failed: %08lx\n", (unsigned long)hr); return false; }
    D3D11_SAMPLER_DESC sm = {}; sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sm.ComparisonFunc = D3D11_COMPARISON_NEVER; sm.MaxLOD = D3D11_FLOAT32_MAX;
    sm.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; if (FAILED(dx.dev->CreateSamplerState(&sm, &dx.sp_point))) return false;
    sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; if (FAILED(dx.dev->CreateSamplerState(&sm, &dx.sp_lin))) return false;
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = 16; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(dx.dev->CreateBuffer(&bd, nullptr, &dx.pcb))) return false;
    dx.ok = true; fprintf(stderr, "[gpu] presenter ready\n");
    {   // post passes: if anything here fails the picture still shows, just without the upscaler and the menu
        ID3DBlob *pv = nullptr, *e2 = nullptr; bool good = true;
        hr = dx.compile(kPostShader, strlen(kPostShader), "post", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &pv, &e2);
        if (FAILED(hr)) { fprintf(stderr, "[gpu] post vertex shader: %s\n", e2 ? (const char*)e2->GetBufferPointer() : "?"); good = false; }
        else if (FAILED(dx.dev->CreateVertexShader(pv->GetBufferPointer(), pv->GetBufferSize(), nullptr, &dx.post_vs))) good = false;
        rel(e2); rel(pv);
        struct { const char* n; ID3D11PixelShader** p; } ps[] = { {"ps_easu", &dx.ps_easu}, {"ps_cas", &dx.ps_cas}, {"ps_dim", &dx.ps_dim}, {"ps_ovl", &dx.ps_ovl} };
        for (auto& s : ps) {
            if (!good) break;
            ID3DBlob *b2 = nullptr, *e3 = nullptr;
            hr = dx.compile(kPostShader, strlen(kPostShader), "post", nullptr, nullptr, s.n, "ps_4_0", 0, 0, &b2, &e3);
            if (FAILED(hr)) { fprintf(stderr, "[gpu] post shader %s: %s\n", s.n, e3 ? (const char*)e3->GetBufferPointer() : "?"); good = false; }
            else if (FAILED(dx.dev->CreatePixelShader(b2->GetBufferPointer(), b2->GetBufferSize(), nullptr, s.p))) { fprintf(stderr, "[gpu] post shader %s: create failed\n", s.n); good = false; }
            rel(e3); rel(b2);
        }
        if (good) {
            D3D11_BUFFER_DESC cb = {}; cb.ByteWidth = 32; cb.Usage = D3D11_USAGE_DEFAULT; cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            D3D11_BLEND_DESC bd2 = {}; auto& r = bd2.RenderTarget[0]; r.BlendEnable = TRUE; r.SrcBlend = D3D11_BLEND_ONE; r.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; r.BlendOp = D3D11_BLEND_OP_ADD;
            r.SrcBlendAlpha = D3D11_BLEND_ONE; r.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; r.BlendOpAlpha = D3D11_BLEND_OP_ADD; r.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            good = SUCCEEDED(dx.dev->CreateBuffer(&cb, nullptr, &dx.post_cb)) && SUCCEEDED(dx.dev->CreateBlendState(&bd2, &dx.bs_premul));
        }
        dx.post_ok = good;
        fprintf(stderr, "[gpu] upscaler and menu overlay: %s\n", good ? "ready" : "NOT available (plain presenter, no menu picture)");
    }
    return true;
}
bool gpu_present_ready() { return dx.ok; }
void gpu_note_resize() { InterlockedExchange(&g_resized, 1); }

// make sure the picture between the two post passes exists at w x h
static bool ensure_mid(int w, int h) {
    if (dx.mid && dx.mid_w == w && dx.mid_h == h) return true;
    rel(dx.mid_rtv); rel(dx.mid_srv); rel(dx.mid);
    D3D11_TEXTURE2D_DESC td = {}; td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dx.dev->CreateTexture2D(&td, nullptr, &dx.mid)) || FAILED(dx.dev->CreateShaderResourceView(dx.mid, nullptr, &dx.mid_srv)) || FAILED(dx.dev->CreateRenderTargetView(dx.mid, nullptr, &dx.mid_rtv))) {
        rel(dx.mid_rtv); rel(dx.mid_srv); rel(dx.mid); dx.mid_w = dx.mid_h = 0; return false;
    }
    dx.mid_w = w; dx.mid_h = h; return true;
}
// one full screen triangle with a post shader: reads `srv`, writes to `rtv` inside the rectangle (x, y, w, h)
static void post_pass(ID3D11PixelShader* ps, ID3D11ShaderResourceView* srv, float srcw, float srch, ID3D11RenderTargetView* rtv, int x, int y, int w, int h, float sharp, float dim, bool blend) {
    float cbv[8] = { srcw, srch, (float)w, (float)h, (float)x, (float)y, sharp, 0.f };
    if (dim >= 0.f) cbv[2] = dim;      // the dim pass reads its strength from a.z
    dx.ctx->UpdateSubresource(dx.post_cb, 0, nullptr, cbv, 0, 0);
    dx.ctx->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp = { (float)x, (float)y, (float)w, (float)h, 0.f, 1.f }; dx.ctx->RSSetViewports(1, &vp);
    dx.ctx->RSSetState(nullptr); dx.ctx->OMSetBlendState(blend ? dx.bs_premul : nullptr, nullptr, 0xffffffff); dx.ctx->OMSetDepthStencilState(nullptr, 0);
    dx.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); dx.ctx->IASetInputLayout(nullptr);
    dx.ctx->VSSetShader(dx.post_vs, nullptr, 0); dx.ctx->PSSetShader(ps, nullptr, 0);
    dx.ctx->VSSetConstantBuffers(0, 1, &dx.post_cb); dx.ctx->PSSetConstantBuffers(0, 1, &dx.post_cb);
    dx.ctx->PSSetShaderResources(0, 1, &srv);
    dx.ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr; dx.ctx->PSSetShaderResources(0, 1, &none);
}

// draw an RGBA texture (w x h) into the window with 4:3 (source aspect) kept and black bars; call with g_mu held
static void present_srv(ID3D11ShaderResourceView* srv, int w, int h, bool gpu_frame) {
    if (!dx.ok || !srv) return;
    const DispCfg& cfg = display_cfg();
    RECT rc; GetClientRect(dx.hwnd, &rc); int cw = rc.right, ch = rc.bottom; if (cw < 1 || ch < 1) return;
    if (cw != dx.bw || ch != dx.bh) {
        dx.ctx->OMSetRenderTargets(0, nullptr, nullptr); rel(dx.bb_rtv);
        if (FAILED(dx.sc->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0)) || !make_bb_rtv()) { fprintf(stderr, "[gpu] resize failed\n"); dx.ok = false; return; }
        dx.bw = cw; dx.bh = ch;
    }
    int vw, vh; if ((long long)cw * h > (long long)ch * w) { vh = ch; vw = (int)((long long)ch * w / h); } else { vw = cw; vh = (int)((long long)cw * h / w); }
    int vx = (cw - vw) / 2, vy = (ch - vh) / 2;
    const float black[4] = { 0, 0, 0, 1 };
    dx.ctx->OMSetRenderTargets(1, &dx.bb_rtv, nullptr); dx.ctx->ClearRenderTargetView(dx.bb_rtv, black);
    // the upscaler only handles finished GPU frames, only when asked, and not when the shaders are missing
    const bool use_post = dx.post_ok && gpu_frame && cfg.upscaler;
    const bool scaled = std::abs(vw - w) > 1 || std::abs(vh - h) > 1;
    const bool want_cas = use_post && cfg.sharpness > 0;
    const bool want_easu = use_post && vh > h + h / 50 && vw > w;      // bigger than the render: edge directed upscale; smaller: plain filtering below
    bool done = false;
    if (use_post && (want_cas || want_easu) && (!scaled || ensure_mid(vw, vh) || !want_cas)) {
        const float sharp = cfg.sharpness / 10.f;
        if (!scaled) { post_pass(dx.ps_cas, srv, (float)w, (float)h, dx.bb_rtv, vx, vy, vw, vh, sharp, -1.f, false); done = true; }
        else if (want_easu) {
            if (want_cas) { post_pass(dx.ps_easu, srv, (float)w, (float)h, dx.mid_rtv, 0, 0, vw, vh, 0.f, -1.f, false); post_pass(dx.ps_cas, dx.mid_srv, (float)vw, (float)vh, dx.bb_rtv, vx, vy, vw, vh, sharp, -1.f, false); }
            else post_pass(dx.ps_easu, srv, (float)w, (float)h, dx.bb_rtv, vx, vy, vw, vh, 0.f, -1.f, false);
            done = true;
        }
        // (a smaller picture with sharpening only falls through to the plain path: filtering first, no second pass)
    }
    if (!done) {
        int mode = gpu_frame ? (cfg.filter >= 1 ? 1 : 0) : (cfg.filter >= 2 ? 2 : (cfg.filter == 1 ? 1 : 0));
        float sc = (float)vw / (float)w; if (sc < 1.f) sc = 1.f;
        float cbv[4] = { (float)w, (float)h, (float)mode, sc };
        dx.ctx->UpdateSubresource(dx.pcb, 0, nullptr, cbv, 0, 0);
        D3D11_VIEWPORT vp = { (float)vx, (float)vy, (float)vw, (float)vh, 0.f, 1.f }; dx.ctx->RSSetViewports(1, &vp);
        dx.ctx->RSSetState(nullptr); dx.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff); dx.ctx->OMSetDepthStencilState(nullptr, 0);
        dx.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); dx.ctx->IASetInputLayout(nullptr);
        dx.ctx->VSSetShader(dx.pvs, nullptr, 0); dx.ctx->PSSetShader(dx.pps, nullptr, 0);
        dx.ctx->PSSetConstantBuffers(0, 1, &dx.pcb); dx.ctx->PSSetShaderResources(0, 1, &srv);
        ID3D11SamplerState* smp = mode == 0 ? dx.sp_point : dx.sp_lin; dx.ctx->PSSetSamplers(0, 1, &smp);
        dx.ctx->Draw(3, 0);
        ID3D11ShaderResourceView* none = nullptr; dx.ctx->PSSetShaderResources(0, 1, &none);   // the texture may be a render target next frame
    }
    if (dx.ov_on && dx.post_ok && dx.ov_srv) {            // menu: darken everything, then the menu picture
        if (dx.ov_dim > 0.f) post_pass(dx.ps_dim, srv, 1.f, 1.f, dx.bb_rtv, 0, 0, cw, ch, 0.f, dx.ov_dim, true);
        post_pass(dx.ps_ovl, dx.ov_srv, (float)dx.ov_w, (float)dx.ov_h, dx.bb_rtv, dx.ov_x, dx.ov_y, dx.ov_w, dx.ov_h, 0.f, -1.f, true);
    }
    dx.sc->Present(cfg.vsync ? 1 : 0, 0);
}
bool gpu_overlay_available() { return dx.ok && dx.post_ok; }
void gpu_client_size(int& w, int& h) { RECT rc; w = h = 0; if (dx.hwnd && GetClientRect(dx.hwnd, &rc)) { w = rc.right; h = rc.bottom; } }
void gpu_set_overlay(const uint32_t* px, int w, int h, int x, int y, float dim) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!px || !dx.ok || !dx.post_ok) { dx.ov_on = false; return; }
    if (!dx.ov || dx.ov_w != w || dx.ov_h != h) {
        rel(dx.ov_srv); rel(dx.ov);
        D3D11_TEXTURE2D_DESC td = {}; td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DYNAMIC;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE; td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dx.dev->CreateTexture2D(&td, nullptr, &dx.ov)) || FAILED(dx.dev->CreateShaderResourceView(dx.ov, nullptr, &dx.ov_srv))) { rel(dx.ov_srv); rel(dx.ov); dx.ov_on = false; fprintf(stderr, "[gpu] menu texture failed\n"); return; }
        dx.ov_w = w; dx.ov_h = h;
    }
    D3D11_MAPPED_SUBRESOURCE ms;
    if (SUCCEEDED(dx.ctx->Map(dx.ov, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        for (int r = 0; r < h; r++) memcpy((uint8_t*)ms.pData + (size_t)r * ms.RowPitch, px + (size_t)r * w, (size_t)w * 4);
        dx.ctx->Unmap(dx.ov, 0);
    }
    dx.ov_x = x; dx.ov_y = y; dx.ov_dim = dim; dx.ov_on = true;
}
void gpu_present_software(const uint32_t* bgra, int w, int h, void*) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!dx.ok || !w) return;
    if (!dx.swtex || dx.sw_w != w || dx.sw_h != h) {
        rel(dx.swsrv); rel(dx.swtex);
        D3D11_TEXTURE2D_DESC td = {}; td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DYNAMIC; td.BindFlags = D3D11_BIND_SHADER_RESOURCE; td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dx.dev->CreateTexture2D(&td, nullptr, &dx.swtex)) || FAILED(dx.dev->CreateShaderResourceView(dx.swtex, nullptr, &dx.swsrv))) { fprintf(stderr, "[gpu] frame texture failed\n"); dx.ok = false; return; }
        dx.sw_w = w; dx.sw_h = h;
    }
    D3D11_MAPPED_SUBRESOURCE ms;
    if (SUCCEEDED(dx.ctx->Map(dx.swtex, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        for (int y = 0; y < h; y++) memcpy((uint8_t*)ms.pData + (size_t)y * ms.RowPitch, bgra + (size_t)y * w, (size_t)w * 4);
        dx.ctx->Unmap(dx.swtex, 0);
    }
    present_srv(dx.swsrv, w, h, false);
}

// ---------------------------------------------------------------------------------------------------------------------
// the renderer
// ---------------------------------------------------------------------------------------------------------------------
static const char* kSceneShader =
    "cbuffer S : register(b0) { float4 tfactor; int4 ops; int4 aops; float4 misc; };\n"
    "cbuffer V : register(b1) { float4 inv; };\n"
    "struct VI { float2 pos : POSITION; float rhw : TEXCOORD1; float2 uv : TEXCOORD0; float4 col : COLOR0; };\n"
    "struct VO { float4 pos : SV_Position; float2 uv : TEXCOORD0; noperspective float4 col : COLOR0; };\n"
    "VO vs(VI i) {\n"
    "  VO o; float w = 1.0 / max(i.rhw, 1e-6);\n"
    "  float nx = i.pos.x * inv.x * 2.0 - 1.0; float ny = 1.0 - i.pos.y * inv.y * 2.0;\n"
    "#if DEPTH_MODE == 1\n"
    "  float zz = saturate(i.rhw * (1.0 / 1024.0));\n"
    "#else\n"
    "  float zz = 0.5;\n"
    "#endif\n"
    "  o.pos = float4(nx * w, ny * w, zz * w, w); o.uv = i.uv; o.col = i.col.zyxw; return o; }\n"
    "Texture2D tx : register(t0); SamplerState sm : register(s0);\n"
    "float4 arg(int a, float4 d, float4 t) { if (a == 2) return t; if (a == 3) return tfactor; return d; }\n"
    "float4 bl(float4 a, float4 b, int op) {\n"
    "  if (op == 2) return a; if (op == 3) return b; if (op == 4) return a * b; if (op == 5) return min(1.0, a * b * 2.0);\n"
    "  if (op == 6) return min(1.0, a * b * 4.0); if (op == 7) return min(1.0, a + b); return a; }\n"
    "#if DEPTH_MODE == 1\n"
    "struct PO { float4 c : SV_Target; };\n"
    "#else\n"
    "struct PO { float4 c : SV_Target; float d : SV_Depth; };\n"
    "#endif\n"
    "PO ps(VO i) {\n"
    "  float4 diff = i.col; float4 t = float4(1, 1, 1, 1);\n"
    "  bool have = (aops.z & 1) != 0;\n"
    "  if (have) { t = tx.Sample(sm, i.uv); if ((aops.z & 2) == 0) t.a = 1.0; }\n"
    "  float4 px;\n"
    "  if (!have || ops.x == 1) px = diff;\n"
    "  else {\n"
    "    float3 rgb = bl(arg(ops.y, diff, t), arg(ops.z, diff, t), ops.x).rgb;\n"
    "    float al; if (ops.w == 1) al = diff.a; else al = bl(arg(aops.x, diff, t), arg(aops.y, diff, t), ops.w).a;\n"
    "    px = float4(rgb, al);\n"
    "  }\n"
    "  float a8 = floor(px.a * 255.0 + 0.5); float r8 = misc.x;\n"
    "  if ((aops.z & 4) != 0) {\n"
    "    int f = aops.w; bool ok = true;\n"
    "    if (f == 1) ok = false; else if (f == 2) ok = a8 < r8; else if (f == 3) ok = a8 == r8; else if (f == 4) ok = a8 <= r8;\n"
    "    else if (f == 5) ok = a8 > r8; else if (f == 6) ok = a8 != r8; else if (f == 7) ok = a8 >= r8;\n"
    "    if (!ok) discard;\n"
    "  }\n"
    "  if ((aops.z & 8) != 0 && a8 < 0.5) discard;\n"
    "  PO o; o.c = px;\n"
    "  float dq = floor(saturate((log2(i.pos.w) + 12.0) / 30.0) * 65535.0) / 65535.0;\n"
    "#if DEBUG_VIEW == 1\n"
    "  o.c = float4(dq, dq, dq, 1);\n"
    "#endif\n"
    "#if DEPTH_MODE != 1\n"
    "  o.d = dq;\n"
    "#endif\n"
    "  return o;\n"
    "}\n";

struct GV { float x, y, rhw, u, v; uint32_t col; };
struct TexEnt {
    ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* srv = nullptr; int w = 0, h = 0;
    const uint8_t* mem = nullptr; uint32_t pf1 = 0, pf4 = 0; int pitch = 0; bool movie = false;
    uint64_t hash = 0, checked = 0, changed = 0; long serial = -1;
};
struct Cmd {
    int kind = 0;                         // 0 draw, 1 full clear
    GpuState st{}; ID3D11ShaderResourceView* srv = nullptr; bool have_tex = false, tex_alpha = false;
    int cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0; uint32_t first = 0, count = 0;
    bool cclear = false, zclear = false; uint32_t argb = 0;
};
struct Rn {
    bool tried = false, ok = false; int lw = 640, lh = 480, rw = 0, rh = 0, msaa = 1; uint64_t frame = 0;
    ID3D11Texture2D *rt = nullptr, *resolved = nullptr, *depth = nullptr, *staging = nullptr;
    ID3D11RenderTargetView* rtv = nullptr; ID3D11DepthStencilView* dsv = nullptr; ID3D11ShaderResourceView* resolved_srv = nullptr;
    ID3D11VertexShader* vs = nullptr; ID3D11PixelShader* ps = nullptr; ID3D11InputLayout* il = nullptr;
    ID3D11Buffer *vb = nullptr, *scb = nullptr, *vcb = nullptr; uint32_t vb_cap = 0;
    ID3D11SamplerState* samp[2][2] = {};    // [wrap/clamp][point/aniso]
    std::unordered_map<uint32_t, ID3D11BlendState*> bs; std::unordered_map<uint32_t, ID3D11DepthStencilState*> dss; std::unordered_map<uint32_t, ID3D11RasterizerState*> rs;
    std::unordered_map<const void*, TexEnt> tex; ID3D11ShaderResourceView* white = nullptr; ID3D11Texture2D* white_t = nullptr;
    std::vector<GV> verts; std::vector<Cmd> cmds; bool have_frame = false; std::string desc = "software renderer";
    std::vector<Cmd> last_cmds; unsigned tex_gen = 0, last_gen = 0; bool last_valid = false;   // the finished frame's commands (its vertices stay in vb) so a settings change can draw it again
};
static Rn rn;

static void rn_free_targets() { rel(rn.rtv); rel(rn.rt); rel(rn.resolved_srv); rel(rn.resolved); rel(rn.dsv); rel(rn.depth); rel(rn.staging); }
static bool rn_make_targets() {
    const DispCfg& cfg = display_cfg();
    HRESULT hr;
    rn.msaa = cfg.msaa;
    rn.rh = cfg.render_h; rn.rw = (int)((double)rn.lw * cfg.render_h / rn.lh + 0.5);
    UINT maxd = 16384; if (rn.rw > (int)maxd || rn.rh > (int)maxd) { fprintf(stderr, "[gpu] render size too big\n"); return false; }
    while (rn.msaa > 1) { UINT q = 0; if (SUCCEEDED(dx.dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, rn.msaa, &q)) && q > 0) break; rn.msaa /= 2; }
    D3D11_TEXTURE2D_DESC td = {}; td.Width = rn.rw; td.Height = rn.rh; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = rn.msaa; td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | (rn.msaa == 1 ? D3D11_BIND_SHADER_RESOURCE : 0);
    if (FAILED(hr = dx.dev->CreateTexture2D(&td, nullptr, &rn.rt))) { fprintf(stderr, "[gpu] render target failed %08lx\n", (unsigned long)hr); return false; }
    if (FAILED(hr = dx.dev->CreateRenderTargetView(rn.rt, nullptr, &rn.rtv))) return false;
    if (rn.msaa == 1) { rn.resolved = rn.rt; rn.rt->AddRef(); }
    else { D3D11_TEXTURE2D_DESC rd = td; rd.SampleDesc.Count = 1; rd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
           if (FAILED(hr = dx.dev->CreateTexture2D(&rd, nullptr, &rn.resolved))) { fprintf(stderr, "[gpu] resolve target failed %08lx\n", (unsigned long)hr); return false; } }
    if (FAILED(dx.dev->CreateShaderResourceView(rn.resolved, nullptr, &rn.resolved_srv))) return false;
    D3D11_TEXTURE2D_DESC dd = td; dd.Format = DXGI_FORMAT_D32_FLOAT; dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(hr = dx.dev->CreateTexture2D(&dd, nullptr, &rn.depth))) { fprintf(stderr, "[gpu] depth buffer failed %08lx\n", (unsigned long)hr); return false; }
    if (FAILED(dx.dev->CreateDepthStencilView(rn.depth, nullptr, &rn.dsv))) return false;
    return true;
}
static bool rn_make_samplers() {
    const DispCfg& cfg = display_cfg();
    for (int clamp = 0; clamp < 2; clamp++) for (int aniso = 0; aniso < 2; aniso++) {
        rel(rn.samp[clamp][aniso]);
        D3D11_SAMPLER_DESC sm = {}; sm.AddressU = sm.AddressV = sm.AddressW = clamp ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP; sm.ComparisonFunc = D3D11_COMPARISON_NEVER; sm.MaxLOD = D3D11_FLOAT32_MAX;
        bool smooth = aniso && cfg.tex_filter != 0;
        sm.Filter = smooth ? (cfg.aniso > 1 ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_LINEAR) : D3D11_FILTER_MIN_MAG_MIP_POINT; sm.MaxAnisotropy = smooth ? cfg.aniso : 1;
        if (FAILED(dx.dev->CreateSamplerState(&sm, &rn.samp[clamp][aniso]))) return false;
    }
    return true;
}
static bool rn_init() {
    const DispCfg& cfg = display_cfg();
    HRESULT hr;
    if (!rn_make_targets()) return false;
    ID3DBlob *vb = nullptr, *pb = nullptr, *er = nullptr;
    char dm[8], dv[8]; snprintf(dm, sizeof dm, "%d", cfg.depth_mode == 0 ? 0 : 1); snprintf(dv, sizeof dv, "%d", cfg.debug_view ? 1 : 0);
    D3D_SHADER_MACRO macros[] = { { "DEPTH_MODE", dm }, { "DEBUG_VIEW", dv }, { nullptr, nullptr } };
    hr = dx.compile(kSceneShader, strlen(kSceneShader), "scene", macros, nullptr, "vs", "vs_4_0", 0, 0, &vb, &er);
    if (FAILED(hr)) { fprintf(stderr, "[gpu] scene vertex shader: %s\n", er ? (const char*)er->GetBufferPointer() : "?"); rel(er); return false; }
    hr = dx.compile(kSceneShader, strlen(kSceneShader), "scene", macros, nullptr, "ps", "ps_4_0", 0, 0, &pb, &er);
    if (FAILED(hr)) { fprintf(stderr, "[gpu] scene pixel shader: %s\n", er ? (const char*)er->GetBufferPointer() : "?"); rel(er); rel(vb); return false; }
    hr = dx.dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &rn.vs);
    if (SUCCEEDED(hr)) hr = dx.dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &rn.ps);
    if (SUCCEEDED(hr)) {
        D3D11_INPUT_ELEMENT_DESC el[4] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0 } };
        hr = dx.dev->CreateInputLayout(el, 4, vb->GetBufferPointer(), vb->GetBufferSize(), &rn.il);
    }
    rel(vb); rel(pb);
    if (FAILED(hr)) { fprintf(stderr, "[gpu] scene shader setup failed %08lx\n", (unsigned long)hr); return false; }
    D3D11_BUFFER_DESC bd = {}; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.ByteWidth = 64; if (FAILED(dx.dev->CreateBuffer(&bd, nullptr, &rn.scb))) return false;
    bd.ByteWidth = 16; if (FAILED(dx.dev->CreateBuffer(&bd, nullptr, &rn.vcb))) return false;
    float inv[4] = { 1.f / rn.lw, 1.f / rn.lh, 0, 0 }; dx.ctx->UpdateSubresource(rn.vcb, 0, nullptr, inv, 0, 0);
    if (!rn_make_samplers()) return false;
    { D3D11_TEXTURE2D_DESC wd = {}; wd.Width = 1; wd.Height = 1; wd.MipLevels = 1; wd.ArraySize = 1; wd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; wd.SampleDesc.Count = 1; wd.Usage = D3D11_USAGE_DEFAULT; wd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      uint32_t px = 0xffffffff; D3D11_SUBRESOURCE_DATA sd = { &px, 4, 4 };
      if (FAILED(dx.dev->CreateTexture2D(&wd, &sd, &rn.white_t)) || FAILED(dx.dev->CreateShaderResourceView(rn.white_t, nullptr, &rn.white))) return false; }
    const float black[4] = { 0, 0, 0, 1 }; dx.ctx->ClearRenderTargetView(rn.rtv, black); dx.ctx->ClearDepthStencilView(rn.dsv, D3D11_CLEAR_DEPTH, 0.f, 0);
    char b[200]; snprintf(b, sizeof b, "GPU renderer %dx%d, %dx MSAA, %s texture filtering, anisotropy %d, mipmaps %s", rn.rw, rn.rh, rn.msaa, cfg.tex_filter ? "smooth" : "nearest", cfg.tex_filter ? cfg.aniso : 1, cfg.mipmaps ? "on" : "off");
    rn.desc = b; fprintf(stderr, "[gpu] %s\n", b);
    return true;
}
bool gpu_render_active() {
    if (rn.tried) return rn.ok;
    const DispCfg& cfg = display_cfg();
    rn.tried = true;
    if (!cfg.renderer || !cfg.gpu_present) return false;
    display_ensure_window();
    if (!dx.ok) { fprintf(stderr, "[gpu] no Direct3D 11 window: the software renderer stays on\n"); return false; }
    std::lock_guard<std::mutex> lk(g_mu);
    rn.ok = rn_init();
    if (!rn.ok) fprintf(stderr, "[gpu] renderer setup failed: the software renderer stays on\n");
    return rn.ok;
}
void gpu_set_logical(int w, int h) { if (!rn.tried && w > 0 && h > 0) { rn.lw = w; rn.lh = h; } }
const char* gpu_describe() { return rn.desc.c_str(); }

// ---- textures ----
static uint64_t hash_bytes(const uint8_t* p, size_t n) {
    uint64_t h = 0x9E3779B97F4A7C15ull; size_t i = 0;
    for (; i + 8 <= n; i += 8) { uint64_t w; memcpy(&w, p + i, 8); h = (h ^ w) * 0xff51afd7ed558ccdull; h ^= h >> 32; }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}
static ID3D11ShaderResourceView* tex_for(const GpuTexSrc& s, bool& has_alpha) {
    const DispCfg& cfg = display_cfg();
    TexEnt& e = rn.tex[s.key];
    RTex rt; uint32_t pf565[8] = { 32, 0x40, 0, 16, 0xF800, 0x07E0, 0x001F, 0 };
    const uint32_t* pf = s.movie ? pf565 : s.pf;
    rt.setup(pf); has_alpha = rt.has_alpha;
    bool vq = rt.vq;
    size_t nbytes = s.movie ? (size_t)s.w * s.h * 2 : (vq ? 2048 + (size_t)(s.w / 2) * (s.h / 2) : (size_t)s.pitch * s.h);
    bool same = e.t && e.w == s.w && e.h == s.h && e.mem == s.mem && e.pf1 == s.pf[1] && e.pf4 == s.pf[4] && e.pitch == s.pitch && e.movie == s.movie;
    if (same) {
        if (s.movie) { if (e.serial == s.serial) return e.srv; }
        else {
            if (e.checked == rn.frame + 1) return e.srv;                // already looked at this frame
            e.checked = rn.frame + 1;
            const uint8_t* mem = s.mem; uint64_t h = hash_bytes(mem, nbytes);
            if (h == e.hash) return e.srv;
            e.hash = h; e.changed = rn.frame;
        }
    }
    // (re)create / refill
    std::vector<uint32_t> px((size_t)s.w * s.h);
    if (s.movie) {
        const uint16_t* src = s.pix565;
        for (size_t i = 0; i < px.size(); i++) { uint16_t v = src[i]; uint32_t r = ((v >> 11) & 31) * 255 / 31, g = ((v >> 5) & 63) * 255 / 63, b = (v & 31) * 255 / 31; px[i] = 0xff000000u | (b << 16) | (g << 8) | r; }
    } else {
        rt.p = s.mem; rt.w = s.w; rt.h = s.h; rt.pitch = s.pitch;
        const bool alpha = rt.has_alpha;
        for (int y = 0; y < s.h; y++) for (int x = 0; x < s.w; x++) {
            uint32_t a = rt.fetch(x, y); if (!alpha) a |= 0xff000000u;
            px[(size_t)y * s.w + x] = (a & 0xff00ff00u) | ((a >> 16) & 0xff) | ((a & 0xff) << 16);   // ARGB -> ABGR bytes = RGBA in memory
        }
    }
    bool need_new = !e.t || e.w != s.w || e.h != s.h || e.movie != s.movie;
    bool mips = cfg.mipmaps && cfg.tex_filter && !s.movie;
    if (need_new) {
        if (e.srv) rn.tex_gen++;
        rel(e.srv); rel(e.t);
        D3D11_TEXTURE2D_DESC td = {}; td.Width = s.w; td.Height = s.h; td.MipLevels = mips ? 0 : 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (mips ? D3D11_BIND_RENDER_TARGET : 0); td.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
        if (FAILED(dx.dev->CreateTexture2D(&td, nullptr, &e.t)) || FAILED(dx.dev->CreateShaderResourceView(e.t, nullptr, &e.srv))) { fprintf(stderr, "[gpu] texture %dx%d failed\n", s.w, s.h); rel(e.srv); rel(e.t); return rn.white; }
    }
    dx.ctx->UpdateSubresource(e.t, 0, nullptr, px.data(), (UINT)s.w * 4, 0);
    if (mips) dx.ctx->GenerateMips(e.srv);
    e.w = s.w; e.h = s.h; e.mem = s.mem; e.pf1 = s.pf[1]; e.pf4 = s.pf[4]; e.pitch = s.pitch; e.movie = s.movie; e.serial = s.serial;
    if (!s.movie) { e.hash = hash_bytes(s.mem, nbytes); e.checked = rn.frame + 1; }
    return e.srv;
}

// ---- recording ----
static bool same_batch(const Cmd& c, const GpuState& s, ID3D11ShaderResourceView* srv, int cx0, int cy0, int cx1, int cy1) {
    const GpuState& o = c.st;
    return c.kind == 0 && c.srv == srv && c.cx0 == cx0 && c.cy0 == cy0 && c.cx1 == cx1 && c.cy1 == cy1 && o.zenable == s.zenable && o.zwrite == s.zwrite && o.ablend == s.ablend && o.atest == s.atest &&
        o.colorwrite == s.colorwrite && o.zfunc == s.zfunc && o.srcblend == s.srcblend && o.dstblend == s.dstblend && o.aref == s.aref && o.afunc == s.afunc && o.cull == s.cull && o.tfactor == s.tfactor &&
        o.colorop == s.colorop && o.colorarg1 == s.colorarg1 && o.colorarg2 == s.colorarg2 && o.alphaop == s.alphaop && o.alphaarg1 == s.alphaarg1 && o.alphaarg2 == s.alphaarg2 && o.addr == s.addr;
}
void gpu_tri(const GpuState& s, const GpuTexSrc* tex, const GpuVert* v3, int cx0, int cy0, int cx1, int cy1) {
    if (!rn.ok) return;
    for (int i = 0; i < 3; i++) if (!std::isfinite(v3[i].x) || !std::isfinite(v3[i].y) || !std::isfinite(v3[i].rhw) || !std::isfinite(v3[i].u) || !std::isfinite(v3[i].v)) return;
    ID3D11ShaderResourceView* srv = nullptr; bool alpha = false;
    if (tex && (tex->mem || (tex->movie && tex->pix565))) {
        static const void* lk_key = nullptr; static uint64_t lk_frame = ~0ull; static long lk_ser = -1; static ID3D11ShaderResourceView* lk_srv = nullptr; static bool lk_alpha = false;
        if (lk_key == tex->key && lk_frame == rn.frame && lk_ser == tex->serial && lk_srv) { srv = lk_srv; alpha = lk_alpha; }
        else { std::lock_guard<std::mutex> lk(g_mu); srv = tex_for(*tex, alpha); lk_key = tex->key; lk_frame = rn.frame; lk_ser = tex->serial; lk_srv = srv; lk_alpha = alpha; }
    }
    if (!rn.cmds.empty() && same_batch(rn.cmds.back(), s, srv, cx0, cy0, cx1, cy1) && rn.cmds.back().first + rn.cmds.back().count == rn.verts.size()) rn.cmds.back().count += 3;
    else {
        Cmd c; c.kind = 0; c.st = s; c.srv = srv; c.have_tex = srv != nullptr; c.tex_alpha = alpha; c.cx0 = cx0; c.cy0 = cy0; c.cx1 = cx1; c.cy1 = cy1; c.first = (uint32_t)rn.verts.size(); c.count = 3; rn.cmds.push_back(c);
    }
    for (int i = 0; i < 3; i++) rn.verts.push_back({ v3[i].x, v3[i].y, v3[i].rhw, v3[i].u, v3[i].v, v3[i].col });
}
void gpu_clear(bool color, bool depth, uint32_t argb, int x0, int y0, int x1, int y1) {
    if (!rn.ok) return;
    if (x0 <= 0 && y0 <= 0 && x1 >= rn.lw && y1 >= rn.lh) { Cmd c; c.kind = 1; c.cclear = color; c.zclear = depth; c.argb = argb; rn.cmds.push_back(c); return; }
    // a part of the picture: draw a rectangle that ignores the depth test (and writes depth 0 when the depth is cleared)
    Cmd c; c.kind = 0; c.st = GpuState{}; c.st.zenable = depth; c.st.zwrite = depth; c.st.zfunc = 8; c.st.ablend = false; c.st.atest = false; c.st.colorwrite = color; c.st.cull = 1;
    c.st.colorop = 1; c.st.alphaop = 1; c.st.tfactor = 0xffffffff; c.st.srcblend = 2; c.st.dstblend = 1; c.st.addr = 3;
    c.cx0 = 0; c.cy0 = 0; c.cx1 = rn.lw; c.cy1 = rn.lh; c.first = (uint32_t)rn.verts.size(); c.count = 6;
    float rhw = 1.f / 4096.f; uint32_t col = argb | 0xff000000u;
    float X0 = (float)x0, Y0 = (float)y0, X1 = (float)x1, Y1 = (float)y1;
    rn.verts.push_back({ X0, Y0, rhw, 0, 0, col }); rn.verts.push_back({ X1, Y0, rhw, 0, 0, col }); rn.verts.push_back({ X0, Y1, rhw, 0, 0, col });
    rn.verts.push_back({ X1, Y0, rhw, 0, 0, col }); rn.verts.push_back({ X1, Y1, rhw, 0, 0, col }); rn.verts.push_back({ X0, Y1, rhw, 0, 0, col });
    rn.cmds.push_back(c);
}

// ---- state objects ----
static int map_zfunc(int f) { return f == 2 ? 5 : f == 4 ? 7 : f == 5 ? 2 : f == 7 ? 4 : f; }   // the game's depth is 1/w based: nearer is larger
static ID3D11BlendState* get_bs(const GpuState& s) {
    uint32_t key = (s.ablend ? 1u : 0u) | (s.colorwrite ? 2u : 0u) | ((uint32_t)s.srcblend << 4) | ((uint32_t)s.dstblend << 8);
    auto it = rn.bs.find(key); if (it != rn.bs.end()) return it->second;
    D3D11_BLEND_DESC bd = {}; auto& r = bd.RenderTarget[0];
    auto fac = [](int f) { return (D3D11_BLEND)((f >= 1 && f <= 11) ? f : 2); };
    r.BlendEnable = s.ablend && !display_cfg().debug_view; r.SrcBlend = fac(s.srcblend); r.DestBlend = fac(s.dstblend); r.BlendOp = D3D11_BLEND_OP_ADD;
    r.SrcBlendAlpha = D3D11_BLEND_ONE; r.DestBlendAlpha = D3D11_BLEND_ZERO; r.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    r.RenderTargetWriteMask = s.colorwrite ? (D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE) : 0;
    ID3D11BlendState* b = nullptr; HRESULT hr = dx.dev->CreateBlendState(&bd, &b); if (FAILED(hr)) fprintf(stderr, "[gpu] CreateBlendState failed %08lx (src %d dst %d)\n", (unsigned long)hr, s.srcblend, s.dstblend); rn.bs[key] = b; return b;
}
static ID3D11DepthStencilState* get_dss(const GpuState& s) {
    bool zw = s.zenable && s.zwrite && !(s.ablend && s.dstblend == 2);   // additive glows do not write depth
    int f = map_zfunc(s.zfunc);
    uint32_t key = (s.zenable ? 1u : 0u) | (zw ? 2u : 0u) | ((uint32_t)f << 4);
    auto it = rn.dss.find(key); if (it != rn.dss.end()) return it->second;
    D3D11_DEPTH_STENCIL_DESC dd = {}; dd.DepthEnable = s.zenable; dd.DepthWriteMask = zw ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = (D3D11_COMPARISON_FUNC)((f >= 1 && f <= 8) ? f : 8);
    dd.StencilReadMask = dd.StencilWriteMask = 0xff; dd.FrontFace.StencilFunc = dd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS; dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = dd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP; dd.BackFace = dd.FrontFace;
    ID3D11DepthStencilState* d = nullptr; HRESULT hr = dx.dev->CreateDepthStencilState(&dd, &d); if (FAILED(hr)) fprintf(stderr, "[gpu] CreateDepthStencilState failed %08lx (func %d)\n", (unsigned long)hr, f); rn.dss[key] = d; return d;
}
static ID3D11RasterizerState* get_rs(const GpuState& s) {
    uint32_t key = (uint32_t)s.cull;
    auto it = rn.rs.find(key); if (it != rn.rs.end()) return it->second;
    D3D11_RASTERIZER_DESC rd = {}; rd.FillMode = D3D11_FILL_SOLID; rd.FrontCounterClockwise = FALSE; rd.DepthClipEnable = TRUE; rd.ScissorEnable = TRUE; rd.MultisampleEnable = TRUE;
    rd.CullMode = s.cull == 2 ? D3D11_CULL_FRONT : (s.cull == 3 ? D3D11_CULL_BACK : D3D11_CULL_NONE);   // area > 0 (clockwise on screen) is the front
    ID3D11RasterizerState* r = nullptr; HRESULT hr = dx.dev->CreateRasterizerState(&rd, &r); if (FAILED(hr)) fprintf(stderr, "[gpu] CreateRasterizerState failed %08lx\n", (unsigned long)hr); rn.rs[key] = r; return r;
}

// draw a list of recorded commands (vertices are in rn.vb) into the render target, resolve it; call with g_mu held
static uint64_t draw_cmds(const std::vector<Cmd>& cmds) {
    ID3D11DeviceContext* cx = dx.ctx;
    const float sx = (float)rn.rw / rn.lw, sy = (float)rn.rh / rn.lh;
    cx->OMSetRenderTargets(1, &rn.rtv, rn.dsv);
    D3D11_VIEWPORT vp = { 0.f, 0.f, (float)rn.rw, (float)rn.rh, 0.f, 1.f }; cx->RSSetViewports(1, &vp);
    UINT stride = sizeof(GV), off = 0; cx->IASetVertexBuffers(0, 1, &rn.vb, &stride, &off);
    cx->IASetInputLayout(rn.il); cx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cx->VSSetShader(rn.vs, nullptr, 0); cx->PSSetShader(rn.ps, nullptr, 0);
    cx->VSSetConstantBuffers(1, 1, &rn.vcb); cx->PSSetConstantBuffers(0, 1, &rn.scb);
    uint64_t ndraw = 0;
    for (const Cmd& c : cmds) {
        if (c.kind == 1) {
            if (c.cclear) { float col[4] = { ((c.argb >> 16) & 255) / 255.f, ((c.argb >> 8) & 255) / 255.f, (c.argb & 255) / 255.f, 1.f }; cx->ClearRenderTargetView(rn.rtv, col); }
            if (c.zclear) cx->ClearDepthStencilView(rn.dsv, D3D11_CLEAR_DEPTH, 0.f, 0);
            continue;
        }
        if (!c.count || !rn.vb) continue;
        const GpuState& s = c.st;
        D3D11_RECT sr = { (LONG)floorf(c.cx0 * sx), (LONG)floorf(c.cy0 * sy), (LONG)ceilf(c.cx1 * sx), (LONG)ceilf(c.cy1 * sy) };
        sr.left = std::max<LONG>(0, sr.left); sr.top = std::max<LONG>(0, sr.top); sr.right = std::min<LONG>(rn.rw, sr.right); sr.bottom = std::min<LONG>(rn.rh, sr.bottom);
        if (sr.right <= sr.left || sr.bottom <= sr.top) continue;
        cx->RSSetScissorRects(1, &sr);
        cx->RSSetState(get_rs(s)); cx->OMSetDepthStencilState(get_dss(s), 0); cx->OMSetBlendState(get_bs(s), nullptr, 0xffffffff);
        int flags = (c.have_tex ? 1 : 0) | (c.tex_alpha ? 2 : 0) | (s.atest ? 4 : 0) | ((s.ablend && (s.srcblend == 5 || s.srcblend == 6)) ? 8 : 0);
        struct { float tf[4]; int ops[4]; int aops[4]; float misc[4]; } cb;
        cb.tf[0] = ((s.tfactor >> 16) & 255) / 255.f; cb.tf[1] = ((s.tfactor >> 8) & 255) / 255.f; cb.tf[2] = (s.tfactor & 255) / 255.f; cb.tf[3] = (s.tfactor >> 24) / 255.f;
        cb.ops[0] = s.colorop; cb.ops[1] = s.colorarg1; cb.ops[2] = s.colorarg2; cb.ops[3] = s.alphaop;
        cb.aops[0] = s.alphaarg1; cb.aops[1] = s.alphaarg2; cb.aops[2] = flags; cb.aops[3] = s.afunc;
        cb.misc[0] = (float)s.aref; cb.misc[1] = cb.misc[2] = cb.misc[3] = 0;
        cx->UpdateSubresource(rn.scb, 0, nullptr, &cb, 0, 0);
        ID3D11ShaderResourceView* srv = c.srv ? c.srv : rn.white; cx->PSSetShaderResources(0, 1, &srv);
        ID3D11SamplerState* smp = rn.samp[s.addr == 3 ? 1 : 0][1]; cx->PSSetSamplers(0, 1, &smp);
        cx->Draw(c.count, c.first); ndraw++;
    }
    ID3D11ShaderResourceView* none = nullptr; cx->PSSetShaderResources(0, 1, &none);
    if (rn.msaa > 1) cx->ResolveSubresource(rn.resolved, 0, rn.rt, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    return ndraw;
}
// Textures the game released: their graphics card copies are kept until the frame that may still draw them is finished, then freed.
static std::vector<std::pair<ID3D11Texture2D*, ID3D11ShaderResourceView*>> g_dead_tex;
void gpu_forget_texture(const void* key) {
    if (!key || !rn.ok) return;
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = rn.tex.find(key); if (it == rn.tex.end()) return;
    if (it->second.t || it->second.srv) g_dead_tex.push_back({ it->second.t, it->second.srv });
    rn.tex.erase(it); rn.tex_gen++;                    // the last finished frame may use it: do not draw that one again
}
void gpu_end_frame() {
    if (!rn.ok) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (!dx.ok) return;
    ID3D11DeviceContext* cx = dx.ctx;
    if (!rn.verts.empty()) {
        if (rn.verts.size() > rn.vb_cap) {
            rel(rn.vb); rn.vb_cap = (uint32_t)std::max<size_t>(rn.verts.size() * 2, 65536); rn.last_valid = false;
            D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = rn.vb_cap * sizeof(GV); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(dx.dev->CreateBuffer(&bd, nullptr, &rn.vb))) { fprintf(stderr, "[gpu] vertex buffer failed\n"); rn.vb_cap = 0; rn.verts.clear(); rn.cmds.clear(); return; }
        }
        D3D11_MAPPED_SUBRESOURCE ms;
        if (SUCCEEDED(cx->Map(rn.vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) { memcpy(ms.pData, rn.verts.data(), rn.verts.size() * sizeof(GV)); cx->Unmap(rn.vb, 0); }
    }
    {   // The Dreamcast draws opaque things first and the glowing (additive) ones last, whatever order the game sent them in. Additive draws do not write depth,
        // so one sent before the walls would be painted over by them (a pickup's fireball, the glint on a weapon). Between two clears, put them at the end.
        auto additive = [](const Cmd& c) { return c.kind == 0 && c.st.ablend && c.st.dstblend == 2; };
        size_t i = 0, n = rn.cmds.size();
        while (i < n) {
            if (rn.cmds[i].kind != 0) { i++; continue; }
            size_t j = i; while (j < n && rn.cmds[j].kind == 0) j++;
            std::stable_partition(rn.cmds.begin() + i, rn.cmds.begin() + j, [&](const Cmd& c) { return !additive(c); });
            i = j;
        }
    }
    uint64_t ndraw = draw_cmds(rn.cmds);
    for (auto& dt : g_dead_tex) { rel(dt.second); rel(dt.first); } g_dead_tex.clear();   // released textures: nothing recorded can use them any more
    rn.have_frame = true; rn.frame++;
    { static uint64_t n = 0; if (++n % 1800 == 1) fprintf(stderr, "[gpu] frame %llu: %zu draws, %zu vertices, %zu textures cached\n", (unsigned long long)n, (size_t)ndraw, rn.verts.size(), rn.tex.size()); }
    rn.last_cmds.swap(rn.cmds); rn.last_gen = rn.tex_gen; rn.last_valid = !rn.last_cmds.empty() && !rn.verts.empty();
    rn.verts.clear(); rn.cmds.clear();
    present_srv(rn.resolved_srv, rn.rw, rn.rh, true);
}

// the menu changed render height, anti-aliasing, anisotropy or texture filtering: rebuild what depends on them and draw the last frame again
void gpu_apply_settings() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!dx.ok || !rn.ok) return;
    DispCfg& cfg = display_cfg_mut();
    static int cur_h = 0, cur_msaa = 0; if (!cur_h) { cur_h = rn.rh; cur_msaa = rn.msaa; }
    int want_msaa = cfg.msaa, want_h = cfg.render_h;
    if (want_h != cur_h || want_msaa != cur_msaa) {
        dx.ctx->OMSetRenderTargets(0, nullptr, nullptr);
        rn_free_targets();
        if (!rn_make_targets()) {                       // could not (too big, or this card has no such MSAA): go back
            fprintf(stderr, "[gpu] %dp with %dx MSAA failed: going back to %dp %dx\n", want_h, want_msaa, cur_h, cur_msaa);
            rn_free_targets(); cfg.render_h = cur_h; cfg.msaa = cur_msaa;
            if (!rn_make_targets()) { fprintf(stderr, "[gpu] could not rebuild the render targets\n"); rn.ok = false; return; }
        }
        cur_h = cfg.render_h; cur_msaa = cfg.msaa;
        char b[200]; snprintf(b, sizeof b, "GPU renderer %dx%d, %dx MSAA, %s texture filtering, anisotropy %d, mipmaps %s", rn.rw, rn.rh, rn.msaa, cfg.tex_filter ? "smooth" : "nearest", cfg.tex_filter ? cfg.aniso : 1, cfg.mipmaps ? "on" : "off");
        rn.desc = b; fprintf(stderr, "[gpu] now: %s\n", b);
        const float black[4] = { 0, 0, 0, 1 }; dx.ctx->ClearRenderTargetView(rn.rtv, black); dx.ctx->ClearDepthStencilView(rn.dsv, D3D11_CLEAR_DEPTH, 0.f, 0);
        if (rn.last_valid && rn.last_gen == rn.tex_gen && rn.vb) draw_cmds(rn.last_cmds);   // the picture that was on screen, at the new quality
    }
    if (!rn_make_samplers()) fprintf(stderr, "[gpu] could not rebuild the samplers\n");
    if (rn.have_frame) present_srv(rn.resolved_srv, rn.rw, rn.rh, true);
}
void gpu_present_again() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!dx.ok) return;
    if (rn.ok && rn.have_frame) present_srv(rn.resolved_srv, rn.rw, rn.rh, true);
    else if (dx.swsrv) present_srv(dx.swsrv, dx.sw_w, dx.sw_h, false);
}

void gpu_repaint() {                           // the window needs redrawing (moved, resized, uncovered): show the last frame again
    // try_lock: the game thread may be inside ResizeBuffers, which waits for this (window) thread to answer WM_SIZE
    std::unique_lock<std::mutex> lk(g_mu, std::try_to_lock);
    if (!lk.owns_lock() || !dx.ok) return;
    if (rn.ok && rn.have_frame) present_srv(rn.resolved_srv, rn.rw, rn.rh, true);
    else if (dx.swsrv) present_srv(dx.swsrv, dx.sw_w, dx.sw_h, false);
}
bool gpu_save_screenshot(const char* path) {
    if (!rn.ok || !rn.have_frame) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    if (!rn.staging) {
        D3D11_TEXTURE2D_DESC sd = {}; sd.Width = rn.rw; sd.Height = rn.rh; sd.MipLevels = 1; sd.ArraySize = 1; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1; sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dx.dev->CreateTexture2D(&sd, nullptr, &rn.staging))) return false;
    }
    dx.ctx->CopyResource(rn.staging, rn.resolved);
    D3D11_MAPPED_SUBRESOURCE ms; if (FAILED(dx.ctx->Map(rn.staging, 0, D3D11_MAP_READ, 0, &ms))) return false;
    FILE* f = fopen(path, "wb");
    if (!f) { dx.ctx->Unmap(rn.staging, 0); return false; }
    int w = rn.rw, h = rn.rh, rowb = (w * 3 + 3) & ~3; uint32_t size = 54 + rowb * h;
    uint8_t hd[54] = { 'B', 'M' }; memcpy(hd + 2, &size, 4); uint32_t off = 54; memcpy(hd + 10, &off, 4); uint32_t ih = 40; memcpy(hd + 14, &ih, 4);
    int32_t W = w, H = h; memcpy(hd + 18, &W, 4); memcpy(hd + 22, &H, 4); hd[26] = 1; hd[28] = 24;
    fwrite(hd, 1, 54, f);
    std::vector<uint8_t> row(rowb);
    for (int y = h - 1; y >= 0; y--) {
        memset(row.data(), 0, rowb); const uint8_t* src = (const uint8_t*)ms.pData + (size_t)y * ms.RowPitch;
        for (int x = 0; x < w; x++) { row[3 * x] = src[4 * x + 2]; row[3 * x + 1] = src[4 * x + 1]; row[3 * x + 2] = src[4 * x]; }
        fwrite(row.data(), 1, rowb, f);
    }
    fclose(f); dx.ctx->Unmap(rn.staging, 0);
    return true;
}
#endif
