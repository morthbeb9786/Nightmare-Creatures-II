// menu.cpp: the in-game pause menu: Return to Game, Volume, Options (display mode, window size, render resolution, anti-aliasing,
// anisotropic filtering, texture filtering, upscaler, sharpness, frame rate, rumble) and Exit Game. (The screenshot line is gone from the menu: F12 and the controller's Share button still take one.) Every change is applied at once and
// written to display.cfg. Our own code; the text is drawn with the Windows fonts into a picture that the Direct3D presenter shows over the game.
#include "menu.h"
#include "gpu.h"
#include "display.h"
#include "pad.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <cstdarg>
#include <cmath>
extern uint64_t g_flips;
static inline uint64_t g_flips_for_menu() { return g_flips; }

#ifndef _WIN32
bool menu_requested() { return false; }
void menu_run() {}
#else
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX      // so that std::min and std::max work with MSVC
#endif
#include <windows.h>

namespace {
enum Scr { S_MAIN = 0, S_OPT = 1, S_EXIT = 2 };
int g_scr = S_MAIN; int g_sel[3] = { 0, 0, 0 };
bool g_dirty = true;

const int kRenderH[] = { 720, 1080, 1440, 2160 };
const int kWinH[] = { 720, 900, 1080, 1200, 1440, 1620 };
const int kMsaa[] = { 1, 2, 4, 8 };
const int kAniso[] = { 1, 2, 4, 8, 16 };
enum Opt { O_MODE, O_WINSIZE, O_RENDER, O_AA, O_ANISO, O_TEXF, O_UPS, O_SHARP, O_FPS, O_RUMBLE, O_BACK, O_COUNT };

template <size_t N> int idx_of(const int (&a)[N], int v) { int best = 0; for (size_t i = 0; i < N; i++) if (std::abs(a[i] - v) < std::abs(a[best] - v)) best = (int)i; return best; }

std::vector<int> win_heights() { std::vector<int> v; int mx = display_max_window_height(); for (int h : kWinH) if (h <= mx) v.push_back(h); if (v.empty()) v.push_back(mx > 240 ? mx : 720); return v; }

struct Row { std::string label, value; bool enabled = true, arrows = false; int bar = -1; };   // bar: 0..100 draws a slider bar

std::string fmt(const char* f, ...) { char b[200]; va_list ap; va_start(ap, f); vsnprintf(b, sizeof b, f, ap); va_end(ap); return b; }

void options_rows(std::vector<Row>& rows) {
    const DispCfg& c = display_cfg();
    rows.assign(O_COUNT, Row());
    bool fs = c.fullscreen != 0;
    rows[O_MODE] = { "Display mode", fs ? "Fullscreen" : "Windowed", true, true };
    rows[O_WINSIZE] = { "Window size", fmt("%d x %d", c.win_h * 4 / 3, c.win_h), !fs, !fs };
    rows[O_RENDER] = { "Render resolution", c.render_h >= 2160 ? "2160p (4K)" : fmt("%dp", c.render_h), true, true };
    rows[O_AA] = { "Anti-aliasing", c.msaa <= 1 ? "Off" : fmt("MSAA %dx", c.msaa), true, true };
    rows[O_ANISO] = { "Anisotropic filtering", c.aniso <= 1 ? "Off" : fmt("%dx", c.aniso), c.tex_filter != 0, c.tex_filter != 0 };
    rows[O_TEXF] = { "Texture filtering", c.tex_filter ? "Smooth" : "Pixelated", true, true };
    rows[O_UPS] = { "Upscaler", c.upscaler ? "Sharp (FSR-style)" : "Off", true, true };
    rows[O_SHARP] = { "Sharpness", c.sharpness <= 0 ? "Off" : fmt("%d", c.sharpness), c.upscaler != 0, c.upscaler != 0 };
    rows[O_FPS] = { "Frame rate", c.fps_limit >= 60 ? "60 fps" : "30 fps (recommended)", true, true };
    rows[O_RUMBLE] = { "Rumble", c.rumble == 2 ? "Enhanced (default)" : c.rumble == 1 ? "Game default" : "Off", true, true };
    rows[O_BACK] = { "Back", "", true, false };
}

void log_change(const char* what) { fprintf(stderr, "[menu] %s (saved to display.cfg)\n", what); display_cfg_save(); }

// the volume (top level of the menu): left / right in steps of 5; the mixer in com.cpp reads it every tick
void adjust_volume(int dir) {
    DispCfg& c = display_cfg_mut(); int nv = std::min(100, std::max(0, c.volume + dir * 5)); if (nv == c.volume) return;
    c.volume = nv; log_change(fmt("volume: %d%%", nv).c_str()); g_dirty = true;
}

void adjust(int row, int dir) {
    DispCfg& c = display_cfg_mut();
    switch (row) {
    case O_MODE: { bool on = !(c.fullscreen != 0); c.fullscreen = on; display_set_fullscreen(on); log_change(on ? "display mode: fullscreen" : "display mode: windowed"); break; }
    case O_WINSIZE: { if (c.fullscreen) break; auto v = win_heights(); int i = 0; for (size_t k = 0; k < v.size(); k++) if (std::abs(v[k] - c.win_h) < std::abs(v[i] - c.win_h)) i = (int)k;
        i = std::min((int)v.size() - 1, std::max(0, i + dir)); c.win_h = v[i]; display_set_window_height(c.win_h); log_change(fmt("window height: %d", c.win_h).c_str()); break; }
    case O_RENDER: { int i = std::min(3, std::max(0, idx_of(kRenderH, c.render_h) + dir)); c.render_h = kRenderH[i]; gpu_apply_settings(); log_change(fmt("render height: %d", c.render_h).c_str()); break; }
    case O_AA: { int i = std::min(3, std::max(0, idx_of(kMsaa, c.msaa) + dir)); c.msaa = kMsaa[i]; gpu_apply_settings(); log_change(fmt("anti-aliasing: msaa %d", c.msaa).c_str()); break; }
    case O_ANISO: { if (!c.tex_filter) break; int i = std::min(4, std::max(0, idx_of(kAniso, c.aniso) + dir)); c.aniso = kAniso[i]; gpu_apply_settings(); log_change(fmt("anisotropy: %d", c.aniso).c_str()); break; }
    case O_TEXF: { c.tex_filter = c.tex_filter ? 0 : 1; gpu_apply_settings(); log_change(c.tex_filter ? "texture filtering: smooth" : "texture filtering: pixelated"); break; }
    case O_UPS: { c.upscaler = c.upscaler ? 0 : 1; log_change(c.upscaler ? "upscaler: on" : "upscaler: off"); break; }
    case O_SHARP: { if (!c.upscaler) break; c.sharpness = std::min(10, std::max(0, c.sharpness + dir)); log_change(fmt("sharpness: %d", c.sharpness).c_str()); break; }
    case O_FPS: { int want = c.fps_limit >= 60 ? 30 : 60; c.fps_limit = want; log_change(fmt("frame rate: %d fps", want).c_str()); break; }
    case O_RUMBLE: {   // Enhanced -> Game default -> Off (left/right cycle through them)
        static const int order[3] = { 2, 1, 0 }; int i = 0; for (int k = 0; k < 3; k++) if (order[k] == c.rumble) i = k;
        c.rumble = order[(i + (dir < 0 ? 2 : 1)) % 3]; log_change(fmt("rumble: %s", c.rumble == 2 ? "enhanced" : c.rumble == 1 ? "game default" : "off").c_str());
        if (c.rumble == 0) { pad_rumble(false); pad_ambient(0, 0); }                 // off: stop whatever is going now
        else if (c.rumble == 2) pad_pulse(0x6000, 0xA000, 250);                      // a short buzz so you feel the setting
        break; }
    default: break;
    }
    g_dirty = true;
}

// ---- drawing ----
struct Fonts { HFONT title = nullptr, item = nullptr, small = nullptr; };
HFONT mkfont(int px, int weight) { return CreateFontA(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, VARIABLE_PITCH | FF_SWISS, "Segoe UI"); }

struct Txt { std::string s; int x, y, w, h; UINT fmt; COLORREF col; int font; };

void render_menu(int cw, int ch) {
    const DispCfg& cfg = display_cfg();
    std::vector<Row> rows; std::string title, hint; std::vector<std::pair<std::string, COLORREF>> notes;
    // the launcher's palette: warm cream text, dark red borders, a blood-red highlight, amber window light
    const COLORREF WHITE = RGB(244, 226, 214), GOLD = RGB(255, 204, 130), GREY = RGB(176, 146, 138), WARN = RGB(255, 130, 110), DIM = RGB(110, 96, 100);
    if (g_scr == S_MAIN) {
        title = "PAUSED"; rows = { { "Return to Game", "" }, { "Volume", fmt("%d%%", cfg.volume), true, true, cfg.volume }, { "Options", "" }, { "Exit Game", "" } };
        hint = "Up / Down: choose    Left / Right: volume    Enter or A: accept    Esc or View: return";
    } else if (g_scr == S_EXIT) {
        title = "EXIT THE GAME?"; rows = { { "No, keep playing", "" }, { "Yes, exit", "" } };
        hint = "Up / Down: choose     Enter or A: accept     Esc or B: back";
    } else {
        title = "OPTIONS"; options_rows(rows);
        hint = "Up / Down: choose     Left / Right: change     Esc or B: back";
        if (cfg.fps_limit >= 60) { notes.push_back({ "The game was made to run at 30 fps. At 60 fps some bugs can happen,", WARN });
                                   notes.push_back({ "for example in level 1 you can be pulled back from the pool ledge.", WARN });
                                   notes.push_back({ "Go back to 30 fps if something looks wrong.", WARN }); }
        else notes.push_back({ "30 fps is how the game was made and is the recommended setting.", GREY });
        notes.push_back({ "Rumble: Enhanced adds combat feel; Game default is the original.", GREY });
        notes.push_back({ "Changes apply at once and are saved to display.cfg.", GREY });
    }
    const int n = (int)rows.size();
    int fs = std::min(56, std::max(14, ch / 30));
    auto need = [&](int f) { return f + f * 2 + n * (f * 17 / 10) + (notes.empty() ? 0 : f / 2 + (int)notes.size() * (f * 10 / 8)) + f * 2 + f * 3; };      // the whole panel, including the street under the hint line
    while (fs > 12 && need(fs) > ch - 10) fs--;
    const int pad = fs, rowh = fs * 17 / 10, skyh = fs * 3;
    int pw = std::min(cw - 20, fs * 33), titleh = fs * 2, noteh = (int)notes.size() * (fs * 10 / 8), hinth = fs * 2;
    int ph = pad + titleh + n * rowh + (notes.empty() ? 0 : fs / 2 + noteh) + hinth + skyh;
    if (pw < 100 || ph > ch - 10) { ph = std::min(ph, ch - 10); }
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = pw; bi.bmiHeader.biHeight = -ph; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr; HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); DeleteDC(dc); return; }
    HGDIOBJ oldbmp = SelectObject(dc, bmp); memset(bits, 0, (size_t)pw * ph * 4);
    HFONT ft = mkfont(fs * 13 / 10, FW_BOLD), fi = mkfont(fs, FW_SEMIBOLD), fsm = mkfont(fs * 78 / 100, FW_NORMAL);
    SetBkMode(dc, TRANSPARENT);
    // panel picture (premultiplied RGBA, bytes R G B A). It echoes the launcher: a dark night sky, a red moon, a row of houses with lit windows, dark red borders.
    std::vector<uint32_t> px((size_t)pw * ph);
    auto put = [&](int x, int y, int r, int g, int b, int a) { if (x < 0 || y < 0 || x >= pw || y >= ph) return; px[(size_t)y * pw + x] = (uint32_t)(r * a / 255) | ((uint32_t)(g * a / 255) << 8) | ((uint32_t)(b * a / 255) << 16) | ((uint32_t)a << 24); };
    auto over = [&](int x, int y, int r, int g, int b, int a) {
        if (x < 0 || y < 0 || x >= pw || y >= ph || a <= 0) return; uint32_t d = px[(size_t)y * pw + x]; int inv = 255 - a;
        px[(size_t)y * pw + x] = (uint32_t)(r * a / 255 + (int)(d & 255) * inv / 255) | ((uint32_t)(g * a / 255 + (int)((d >> 8) & 255) * inv / 255) << 8) | ((uint32_t)(b * a / 255 + (int)((d >> 16) & 255) * inv / 255) << 16) | ((uint32_t)(a + (int)((d >> 24) & 255) * inv / 255) << 24); };
    for (int y = 0; y < ph; y++) {                                                                                                                            // night sky: dark above, a dull red glow at the horizon where the houses stand against it
        int t = y * 255 / std::max(1, ph - 1); double hg = std::max(0.0, 1.0 - std::fabs(y - ph * 0.88) / (ph * 0.30)); hg *= hg; int gr = (int)(70 * hg), gg = (int)(22 * hg), gb = (int)(34 * hg);
        for (int x = 0; x < pw; x++) put(x, y, 24 - 14 * t / 255 + gr, 10 - 5 * t / 255 + gg, 30 - 16 * t / 255 + gb, 238); }
    { double mx = pw - fs * 2.4, my = fs * 1.6, R = ph * 0.55; int mr = std::max(5, fs * 9 / 10);                                                          // the red moon (in the title band) and its haze
      for (int y = 0; y < ph; y++) for (int x = 0; x < pw; x++) { double dx = x - mx, dy = (y - my) * 0.9, d = std::sqrt(dx * dx + dy * dy); if (d < R) { double f = 1.0 - d / R; over(x, y, 170, 34, 30, (int)(f * f * 100)); } }
      for (int y = (int)my - mr; y <= (int)my + mr; y++) for (int x = (int)mx - mr; x <= (int)mx + mr; x++) { double dx = x - mx, dy = y - my; if (dx * dx + dy * dy <= (double)mr * mr) over(x, y, 214, 56, 44, 190); } }
    { unsigned seed = 12345; auto rnd = [&]() { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; };                                               // the street of houses along the bottom
      int x = 0; const int ground = ph;
      while (x < pw) {
          int hw = std::max(14, pw / 12 + (int)(rnd() % std::max(1, pw / 14))), hh = skyh * 30 / 100 + (int)(rnd() % std::max(1, skyh * 35 / 100)); bool roof = (rnd() % 3) != 0; int top = ground - hh;
          for (int xx = x; xx < std::min(pw, x + hw); xx++) {
              int rt = top; if (roof) { int mid = x + hw / 2, dxm = std::abs(xx - mid); rt = top - std::min(skyh / 4, std::max(0, (hw / 2 - dxm) * 9 / 10)); }
              for (int yy = std::max(0, rt); yy < ground; yy++) over(xx, yy, 9, 5, 12, 255);
          }
          int ww = std::max(2, fs / 6), wh = std::max(3, fs / 4);
          for (int wy = top + wh; wy + wh < ground - 2; wy += wh * 2) for (int wx = x + ww * 2; wx + ww < x + hw - ww; wx += ww * 3) if ((rnd() % 100) < 38) for (int yy = 0; yy < wh; yy++) for (int xx = 0; xx < ww; xx++) over(wx + xx, wy + yy, 255, 190, 92, 175);
          x += hw + 1 + (int)(rnd() % 4);
      } }
    const int BR = 150, BG = 52, BB = 50;                                                                                                                           // dark red border like the launcher's buttons
    for (int t = 0; t < 2; t++) for (int x = 0; x < pw; x++) { put(x, t, BR, BG, BB, 255); put(x, ph - 1 - t, BR, BG, BB, 255); }
    for (int t = 0; t < 2; t++) for (int y = 0; y < ph; y++) { put(t, y, BR, BG, BB, 255); put(pw - 1 - t, y, BR, BG, BB, 255); }
    for (int x = 4; x < pw - 4; x++) { over(x, 4, 90, 30, 34, 200); over(x, ph - 5, 90, 30, 34, 200); }
    for (int y = 4; y < ph - 4; y++) { over(4, y, 90, 30, 34, 200); over(pw - 5, y, 90, 30, 34, 200); }
    int sel = g_sel[g_scr]; if (sel >= n) sel = n - 1;
    int y0 = pad + titleh;
    for (int r = 0; r < n; r++) if (r == sel) {                                                                                                                      // the chosen row: blood red with a bright edge, like a hot launcher button
        int ya = y0 + r * rowh, yb = y0 + (r + 1) * rowh - 2;
        for (int y = ya; y < yb; y++) for (int x = pad / 2; x < pw - pad / 2; x++) put(x, y, 74, 14, 24, 238);
        for (int x = pad / 2; x < pw - pad / 2; x++) { put(x, ya, 236, 96, 80, 255); put(x, yb - 1, 236, 96, 80, 255); }
        for (int y = ya; y < yb; y++) { put(pad / 2, y, 236, 96, 80, 255); put(pw - pad / 2 - 1, y, 236, 96, 80, 255); }
    }
    for (int r = 0; r < n; r++) if (rows[r].bar >= 0) {                                                                                                              // slider bar (the volume row): a dark track with a red fill
        int bh = std::max(4, fs * 3 / 10), bw = fs * 8, bx1 = pw - pad - fs * 6 - fs / 2, bx0 = bx1 - bw, by = y0 + r * rowh + (rowh - 2 - bh) / 2, fillx = bx0 + bw * rows[r].bar / 100;
        bool en = rows[r].enabled;
        for (int y = by; y < by + bh; y++) for (int x = bx0; x < bx1; x++) put(x, y, 40, 16, 22, 255);
        for (int y = by; y < by + bh; y++) for (int x = bx0; x < fillx; x++) put(x, y, en ? 214 : 110, en ? 56 : 60, en ? 44 : 60, 255);
        for (int x = bx0 - 1; x <= bx1; x++) { put(x, by - 1, 150, 52, 50, 255); put(x, by + bh, 150, 52, 50, 255); }
        for (int y = by - 1; y <= by + bh; y++) { put(bx0 - 1, y, 150, 52, 50, 255); put(bx1, y, 150, 52, 50, 255); }
        int kx = std::min(bx1 - 2, std::max(bx0, fillx)); for (int y = by - 3; y < by + bh + 3; y++) for (int x = kx - 2; x <= kx + 2; x++) put(x, y, 244, 226, 214, 255);   // the knob
    }
    // text
    auto draw = [&](HFONT f, const std::string& s, int x, int y, int w, int h, UINT fl, COLORREF col) { SelectObject(dc, f); SetTextColor(dc, col); RECT rc = { x, y, x + w, y + h }; DrawTextA(dc, s.c_str(), (int)s.size(), &rc, fl | DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER); };
    draw(ft, title, 2, pad / 2 + 2, pw, titleh, DT_CENTER, RGB(120, 20, 22));      // the launcher's title look: dark red shadow, cream letters
    draw(ft, title, 0, pad / 2, pw, titleh, DT_CENTER, RGB(238, 214, 196));
    for (int r = 0; r < n; r++) {
        const Row& rw = rows[r]; bool s = r == sel; COLORREF col = !rw.enabled ? DIM : (s ? GOLD : WHITE);
        draw(fi, rw.label, pad, y0 + r * rowh, pw - 2 * pad, rowh - 2, DT_LEFT, col);
        if (!rw.value.empty()) { std::string v = (rw.arrows && s) ? "<  " + rw.value + "  >" : rw.value; draw(fi, v, pad, y0 + r * rowh, pw - 2 * pad, rowh - 2, DT_RIGHT, col); }
    }
    int ny = y0 + n * rowh + fs / 2;
    for (auto& nt : notes) { draw(fsm, nt.first, pad, ny, pw - 2 * pad, fs * 10 / 8, DT_LEFT, nt.second); ny += fs * 10 / 8; }
    draw(fsm, hint, 0, ph - hinth - skyh, pw, hinth - fs / 4, DT_CENTER, GREY);
    GdiFlush();
    const uint32_t* tp = (const uint32_t*)bits;
    for (size_t i = 0; i < (size_t)pw * ph; i++) {
        uint32_t t = tp[i] & 0xffffff; if (!t) continue;
        int tb = t & 255, tg = (t >> 8) & 255, tr = (t >> 16) & 255, ta = std::max(tr, std::max(tg, tb)), inv = 255 - ta; uint32_t d = px[i];
        int dr = d & 255, dg = (d >> 8) & 255, db = (d >> 16) & 255, da = (d >> 24) & 255;
        px[i] = (uint32_t)(tr + dr * inv / 255) | ((uint32_t)(tg + dg * inv / 255) << 8) | ((uint32_t)(tb + db * inv / 255) << 16) | ((uint32_t)(ta + da * inv / 255) << 24);
    }
    SelectObject(dc, oldbmp); DeleteObject(ft); DeleteObject(fi); DeleteObject(fsm); DeleteObject(bmp); DeleteDC(dc);
    gpu_set_overlay(px.data(), pw, ph, (cw - pw) / 2, std::max(0, (ch - ph) / 2), 0.55f);
}

// ---- input ----
struct Btn { bool down = false, prev = false; DWORD since = 0, last = 0; };
bool edge(Btn& b, bool now, bool repeat) {
    DWORD t = GetTickCount(); bool fire = false;
    if (now && !b.prev) { fire = true; b.since = b.last = t; }
    else if (now && repeat && t - b.since > 420 && t - b.last > 90) { fire = true; b.last = t; }
    b.prev = now; return fire;
}
bool anykey_ok() { return display_key_down(VK_RETURN) || display_key_down(VK_SPACE) || (pad_menu_state() & (2 | 4 | 8)); }
}  // namespace

bool menu_requested() {
    static bool prev_esc = false;
    if (!gpu_overlay_available()) return false;
    bool down = display_key_down(VK_ESCAPE), tap = display_key_pressed_since(VK_ESCAPE);
    bool esc_edge = (down || tap) && !prev_esc; prev_esc = down;
    bool view = (pad_menu_edges() & 1) != 0;
    return esc_edge || view;
}

void menu_run() {
    fprintf(stderr, "[menu] opened at flip %llu\n", (unsigned long long)g_flips_for_menu());
    display_cfg_mut().fullscreen = display_is_fullscreen() ? 1 : 0;
    g_scr = S_MAIN; g_sel[0] = 0; g_dirty = true;
    Btn bup, bdn, blf, brt, bok, bbk;
    bup.prev = bdn.prev = blf.prev = brt.prev = bok.prev = bbk.prev = true;   // whatever is held now (the key that opened the menu) does not count until it is let go
    pad_menu_edges();
    int lw = 0, lh = 0; DWORD lastdraw = 0; bool close = false;
    while (!close) {
        int cw, ch; gpu_client_size(cw, ch);
        if (cw != lw || ch != lh) { lw = cw; lh = ch; g_dirty = true; }
        if (g_dirty && cw > 0 && ch > 0) { render_menu(cw, ch); gpu_present_again(); g_dirty = false; lastdraw = GetTickCount(); }
        else if (GetTickCount() - lastdraw > 400) { gpu_present_again(); lastdraw = GetTickCount(); }
        Sleep(8);
        uint32_t ps = pad_menu_state(), pe = pad_menu_edges();
        bool focus = display_have_focus();
        auto K = [&](int vk) { return focus && display_key_down(vk); };
        bool up = edge(bup, K(VK_UP) || (ps & 16) || (pe & 16), true), dn = edge(bdn, K(VK_DOWN) || (ps & 32) || (pe & 32), true);
        bool lf = edge(blf, K(VK_LEFT) || (ps & 64) || (pe & 64), true), rt = edge(brt, K(VK_RIGHT) || (ps & 128) || (pe & 128), true);
        bool ok = edge(bok, K(VK_RETURN) || K(VK_SPACE) || (ps & (2 | 8)) || (pe & (2 | 8)), false);
        bool bk = edge(bbk, K(VK_ESCAPE) || (ps & (1 | 4)) || (pe & (1 | 4)), false);
        if (!(up || dn || lf || rt || ok || bk)) continue;
        std::vector<Row> rows; int n = g_scr == S_MAIN ? 4 : g_scr == S_EXIT ? 2 : O_COUNT; int& sel = g_sel[g_scr];
        if (up) { sel = (sel + n - 1) % n; if (g_scr == S_OPT) { int tries = 0; options_rows(rows); while (!rows[sel].enabled && rows[sel].value.size() && tries++ < n) sel = (sel + n - 1) % n; } }
        if (dn) { sel = (sel + 1) % n; if (g_scr == S_OPT) { int tries = 0; options_rows(rows); while (!rows[sel].enabled && rows[sel].value.size() && tries++ < n) sel = (sel + 1) % n; } }
        g_dirty = true;
        if (g_scr == S_MAIN) {
            if (bk) close = true;
            else if (sel == 1 && (lf || rt)) adjust_volume(lf ? -1 : +1);                                       // the Volume row
            else if (ok) { if (sel == 0) close = true; else if (sel == 2) { g_scr = S_OPT; g_sel[S_OPT] = 0; } else if (sel == 3) { g_scr = S_EXIT; g_sel[S_EXIT] = 0; } }
        } else if (g_scr == S_EXIT) {
            if (bk) g_scr = S_MAIN;
            else if (ok) { if (sel == 0) g_scr = S_MAIN; else { fprintf(stderr, "[menu] exit requested\n"); fflush(stderr); ExitProcess(0); } }
        } else {
            if (bk) { g_scr = S_MAIN; g_sel[S_MAIN] = 2; }
            else if (sel == O_BACK) { if (ok) { g_scr = S_MAIN; g_sel[S_MAIN] = 2; } }
            else if (lf) adjust(sel, -1);
            else if (rt) adjust(sel, +1);
            else if (ok) adjust(sel, +1);
        }
    }
    gpu_set_overlay(nullptr, 0, 0, 0, 0, 0.f); gpu_present_again();
    for (int i = 0; i < 120 && (anykey_ok() || display_key_down(VK_ESCAPE) || (pad_menu_state() & 5)); i++) Sleep(8);   // let go of the buttons before the game sees them
    pad_menu_edges();
    fprintf(stderr, "[menu] closed\n");
}
#endif
