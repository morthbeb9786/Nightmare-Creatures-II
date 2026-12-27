// display.cpp: a plain window that shows each finished frame. On Windows it is a normal window; elsewhere (testing) the
// frames named in NMCII_DUMP (a comma list of frame numbers) are written as .ppm files into the current folder.
#include "display.h"
#include "gpu.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>
volatile int g_shot_n = 0;        // number of the screenshot just saved (the per-draw texture dump goes with it)
volatile int g_shotlog = 0;       // 2 = log every draw of the frame that follows a screenshot (see d3d_dev.inc)
static bool shot_requested();     // F12 pressed since the last frame (works even while another window has focus)
// F12 saves the frame being shown as a .bmp in screenshots\ (24-bit, opens in any viewer)
static void save_shot(const uint8_t* px, int pitch, int w, int h) {
    static int n = 0; ++n; g_shot_n = n;
    char name[64]; snprintf(name, sizeof name, "screenshots/shot_%03d.bmp", n);
    std::string cmd;
    FILE* f = fopen(name, "wb");
    if (!f) { system("mkdir screenshots 2>nul"); f = fopen(name, "wb"); }
    if (!f) { fprintf(stderr, "[shot] cannot write %s\n", name); return; }
    int rowb = (w * 3 + 3) & ~3; uint32_t size = 54 + rowb * h;
    uint8_t hd[54] = { 'B', 'M' }; memcpy(hd + 2, &size, 4); uint32_t off = 54; memcpy(hd + 10, &off, 4); uint32_t ih = 40; memcpy(hd + 14, &ih, 4);
    int32_t W = w, H = h; memcpy(hd + 18, &W, 4); memcpy(hd + 22, &H, 4); hd[26] = 1; hd[28] = 24;
    fwrite(hd, 1, 54, f);
    std::vector<uint8_t> row(rowb);
    for (int y = h - 1; y >= 0; y--) {
        memset(row.data(), 0, rowb);
        for (int x = 0; x < w; x++) { uint16_t v = ((const uint16_t*)(px + y * pitch))[x];
            row[3 * x] = (uint8_t)((v & 31) * 255 / 31); row[3 * x + 1] = (uint8_t)(((v >> 5) & 63) * 255 / 63); row[3 * x + 2] = (uint8_t)(((v >> 11) & 31) * 255 / 31); }
        fwrite(row.data(), 1, rowb, f);
    }
    fclose(f); fprintf(stderr, "[shot] saved %s\n", name);
}
static void dump_frame(const uint8_t* px, int pitch, int w, int h) {
    if (g_shotlog == 2) g_shotlog = 0;
    { static long at = getenv("NMCII_SHOTAT") ? atol(getenv("NMCII_SHOTAT")) : -1; static long fr = 0; if (at >= 0 && ++fr == at) { save_shot(px, pitch, w, h); g_shotlog = 2; } }
    if (shot_requested()) { save_shot(px, pitch, w, h); g_shotlog = 2; }
    static long frame = 0; frame++;
    const char* e = getenv("NMCII_DUMP"); if (!e) return;
    std::string s = std::string(",") + e + ",";
    if (s.find("," + std::to_string(frame) + ",") == std::string::npos) return;
    const char* dir = getenv("NMCII_DUMP_DIR");
    std::string name = std::string(dir ? dir : ".") + "/frame" + std::to_string(frame) + ".ppm";
    FILE* f = fopen(name.c_str(), "wb"); if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        uint16_t v = ((const uint16_t*)(px + y * pitch))[x];
        uint8_t rgb[3] = { (uint8_t)(((v >> 11) & 31) * 255 / 31), (uint8_t)(((v >> 5) & 63) * 255 / 63), (uint8_t)((v & 31) * 255 / 31) };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}
void display_window(const uint8_t* px, int pitch, int w, int h);
void display_present(const uint8_t* px, int pitch, int w, int h) { dump_frame(px, pitch, w, h); display_window(px, pitch, w, h); }
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <thread>
#include <mutex>
#include <atomic>
static std::vector<uint32_t> g_pix;
static std::mutex g_pm;
static int g_w = 0, g_h = 0;
static HWND g_hwnd = nullptr;
static std::atomic<bool> g_ready{false};

// ---- borderless fullscreen toggle (F11 or Alt+Enter) ----
static bool g_fs = false;
static void toggle_fullscreen(HWND h) {
    bool& fs = g_fs; static RECT saved; static LONG_PTR style = 0;
    if (!fs) {
        style = GetWindowLongPtrA(h, GWL_STYLE); GetWindowRect(h, &saved);
        MONITORINFO mi = {}; mi.cbSize = sizeof mi; GetMonitorInfoA(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongPtrA(h, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        SetWindowLongPtrA(h, GWL_STYLE, style);
        SetWindowPos(h, HWND_NOTOPMOST, saved.left, saved.top, saved.right - saved.left, saved.bottom - saved.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    fs = !fs; fprintf(stderr, "[display] fullscreen %s\n", fs ? "on" : "off");
}
static LRESULT CALLBACK wproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CLOSE: ExitProcess(0); return 0;
    case WM_SIZE: gpu_note_resize(); break;
    case WM_APP + 1: if ((w != 0) != g_fs) toggle_fullscreen(h); return 0;                 // menu: fullscreen on / off
    case WM_APP + 2: {                                                                      // menu: window height (windowed mode only)
        if (g_fs) return 0;
        RECT wa; SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
        int ch = (int)w, availh = (wa.bottom - wa.top) - 80; if (ch > availh) ch = availh;
        int cw = ch * 4 / 3, availw = (wa.right - wa.left) - 16; if (cw > availw) { cw = availw; ch = cw * 3 / 4; }
        RECT r = { 0, 0, cw, ch }; AdjustWindowRect(&r, GetWindowLongA(h, GWL_STYLE), FALSE);
        SetWindowPos(h, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_KEYDOWN: if (w == VK_F11) { toggle_fullscreen(h); return 0; } break;
    case WM_SYSKEYDOWN: if (w == VK_RETURN && (l & (1 << 29))) { toggle_fullscreen(h); return 0; } break;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        std::lock_guard<std::mutex> lk(g_pm);
        if (gpu_present_ready()) gpu_repaint();
        else if (g_w) {
            BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = g_w; bi.bmiHeader.biHeight = -g_h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
            RECT rc; GetClientRect(h, &rc);
            SetStretchBltMode(dc, COLORONCOLOR);
            StretchDIBits(dc, 0, 0, rc.right, rc.bottom, 0, 0, g_w, g_h, g_pix.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        }
        EndPaint(h, &ps); return 0; }
    default: break;
    }
    return DefWindowProcA(h, m, w, l);
}
static void window_thread() {
    const DispCfg& g_cfg = display_cfg();
    WNDCLASSA wc = {}; wc.lpfnWndProc = wproc; wc.hInstance = GetModuleHandleA(nullptr); wc.lpszClassName = "nmcii_window"; wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    RegisterClassA(&wc);
    RECT wa; SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    int ch = g_cfg.win_h, availh = (wa.bottom - wa.top) - 80; if (ch > availh) ch = availh;   // never taller than the screen (title bar and borders need room)
    int cw = ch * 4 / 3, availw = (wa.right - wa.left) - 16; if (cw > availw) { cw = availw; ch = cw * 3 / 4; }
    RECT r = { 0, 0, cw, ch }; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_hwnd = CreateWindowA("nmcii_window", "nmcii", WS_OVERLAPPEDWINDOW | WS_VISIBLE, wa.left + 20, wa.top + 20, r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr);
    if (g_cfg.gpu_present) { gpu_window_init(g_hwnd); if (!gpu_present_ready()) fprintf(stderr, "[gpu] presenter not available: falling back to the plain window\n"); }
    if (g_cfg.fullscreen) toggle_fullscreen(g_hwnd);
    g_ready = true;
    MSG msg; while (GetMessageA(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
}
void display_ensure_window() {
    static bool started = false;
    if (!started) { started = true; std::thread(window_thread).detach(); while (!g_ready) Sleep(1); }
}
static void fps_tick() {     // once a second: window title and the [perf] line
    static DWORD t0 = 0; static int n = 0; DWORD t = GetTickCount(); n++; if (!t0) t0 = t;
    if (t - t0 >= 1000) {
        char s[64]; snprintf(s, sizeof s, "nmcii - %.1f fps", n * 1000.0 / (t - t0)); SetWindowTextA(g_hwnd, s);
        fprintf(stderr, "[perf] fps=%.1f draws=%llu verts=%llu draw_ms=%.0f blt_ms=%.0f movie_ms=%.0f sleep_ms=%.0f of %u ms\n", n * 1000.0 / (t - t0), g_perf_draws, g_perf_verts, g_perf_draw_ms, g_perf_blt_ms, g_perf_movie_ms, g_perf_sleep_ms, (unsigned)(t - t0));
        g_perf_draws = g_perf_verts = 0; g_perf_draw_ms = g_perf_blt_ms = g_perf_movie_ms = g_perf_sleep_ms = 0; t0 = t; n = 0;
    }
}
void display_present_gpu() {
    if (g_shotlog == 2) g_shotlog = 0;
    gpu_end_frame();
    bool shot = shot_requested();
    { static long at = getenv("NMCII_SHOTAT") ? atol(getenv("NMCII_SHOTAT")) : -1; static long fr = 0; if (at >= 0 && ++fr == at) shot = true; }
    if (shot) {
        static int n = 0; ++n; g_shot_n = n; char name[64]; snprintf(name, sizeof name, "screenshots/shot_%03d.bmp", n);
        if (!gpu_save_screenshot(name)) { system("mkdir screenshots 2>nul"); if (!gpu_save_screenshot(name)) fprintf(stderr, "[shot] cannot write %s\n", name); else fprintf(stderr, "[shot] saved %s\n", name); }
        else fprintf(stderr, "[shot] saved %s\n", name);
        g_shotlog = 2;
    }
    fps_tick();
}
void display_window(const uint8_t* px, int pitch, int w, int h) {
    display_ensure_window();
    {
        std::lock_guard<std::mutex> lk(g_pm);
        g_w = w; g_h = h; g_pix.resize((size_t)w * h);
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            uint16_t v = ((const uint16_t*)(px + y * pitch))[x];
            uint32_t r = ((v >> 8) & 0xf8) | ((v >> 13) & 7), g = ((v >> 3) & 0xfc) | ((v >> 9) & 3), b = ((v << 3) & 0xf8) | ((v >> 2) & 7);
            g_pix[(size_t)y * w + x] = (r << 16) | (g << 8) | b;
        }
    }
    if (gpu_present_ready()) gpu_present_software(g_pix.data(), w, h, nullptr);
    else InvalidateRect(g_hwnd, nullptr, FALSE);
    fps_tick();
}
static bool shot_requested() { return (GetAsyncKeyState(VK_F12) & 1) != 0; }
bool ghost_key_pressed() { return (GetAsyncKeyState(VK_F6) & 1) != 0; }
bool display_key_edge(int fkey) {      // true once per key press (polled every frame; beeps so you know it registered)
    static bool prev[13] = {};
    bool down = (GetAsyncKeyState(VK_F1 + fkey - 1) & 0x8000) != 0, edge = down && !prev[fkey];
    prev[fkey] = down;
    if (edge) Beep(fkey == 9 ? 1000 : 600, 60);
    return edge;
}
// ---- in-game menu helpers ----
bool display_have_focus() { return g_hwnd && GetForegroundWindow() == g_hwnd; }
bool display_key_down(int vk) { return display_have_focus() && (GetAsyncKeyState(vk) & 0x8000) != 0; }
bool display_key_pressed_since(int vk) { return display_have_focus() && (GetAsyncKeyState(vk) & 1) != 0; }   // went down since the last call (catches taps shorter than a frame)
bool display_is_fullscreen() { return g_fs; }
void display_set_fullscreen(bool on) { if (g_hwnd) PostMessageA(g_hwnd, WM_APP + 1, on ? 1 : 0, 0); }
void display_set_window_height(int h) { if (g_hwnd) PostMessageA(g_hwnd, WM_APP + 2, h, 0); }
int display_max_window_height() { RECT wa; SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0); int h = (wa.bottom - wa.top) - 80, w = ((wa.right - wa.left) - 16) * 3 / 4; return h < w ? h : w; }
// DirectInput keyboard state: 256 bytes indexed by DIK scan code, bit 7 set while the key is down
void input_keys(uint8_t* dik) {
    static const struct { uint8_t dik; uint8_t vk; } map[] = {
        { 0x1C, VK_RETURN }, { 0x39, VK_SPACE }, { 0x0F, VK_TAB }, { 0x0E, VK_BACK },
        { 0xC8, VK_UP }, { 0xD0, VK_DOWN }, { 0xCB, VK_LEFT }, { 0xCD, VK_RIGHT },
        { 0x2A, VK_LSHIFT }, { 0x36, VK_RSHIFT }, { 0x1D, VK_LCONTROL }, { 0x9D, VK_RCONTROL }, { 0x38, VK_LMENU },
        { 0x9C, VK_RETURN }, { 0xC7, VK_HOME }, { 0xCF, VK_END }, { 0xC9, VK_PRIOR }, { 0xD1, VK_NEXT }, { 0xD2, VK_INSERT }, { 0xD3, VK_DELETE },
        { 0x47, VK_NUMPAD7 }, { 0x48, VK_NUMPAD8 }, { 0x49, VK_NUMPAD9 }, { 0x4B, VK_NUMPAD4 }, { 0x4C, VK_NUMPAD5 }, { 0x4D, VK_NUMPAD6 },
        { 0x4F, VK_NUMPAD1 }, { 0x50, VK_NUMPAD2 }, { 0x51, VK_NUMPAD3 }, { 0x52, VK_NUMPAD0 }, { 0x4E, VK_ADD }, { 0x4A, VK_SUBTRACT },
    };
    memset(dik, 0, 256);
    if (const char* sq = getenv("NMCII_KEYSEQ")) {   // scripted test input ("start_flip:dik:hold_flips,..."), also used to test the Windows build under Wine
        extern uint64_t g_flips;
        long now = (long)g_flips; const char* q = sq; long st, hd; unsigned kk; int n;
        static long polls[64]; int ei = 0;
        while (sscanf(q, "%ld:%x:%ld%n", &st, &kk, &hd, &n) == 3) { if (now >= st && now < st + hd && kk < 256 && ei < 64 && polls[ei]++ < 3000) dik[kk] = 0x80; ei++; q += n; if (*q == ',') q++; else break; }
        return;
    }
    if (!g_hwnd || GetForegroundWindow() != g_hwnd) return;
    for (auto& m : map) if (GetAsyncKeyState(m.vk) & 0x8000) dik[m.dik] = 0x80;
    static const uint8_t letters[26] = { 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32, 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C };
    for (int i = 0; i < 26; i++) if (GetAsyncKeyState('A' + i) & 0x8000) dik[letters[i]] = 0x80;
    for (int i = 0; i < 10; i++) if (GetAsyncKeyState('0' + i) & 0x8000) dik[i == 0 ? 0x0B : 0x01 + i] = 0x80;
    for (int i = 0; i < 10; i++) if (GetAsyncKeyState(VK_F1 + i) & 0x8000) dik[0x3B + i] = 0x80;
}
#else
static bool shot_requested() { return false; }
bool display_key_edge(int) { return false; }
bool display_have_focus() { return false; }
bool display_key_down(int) { return false; }
bool display_key_pressed_since(int) { return false; }
bool display_is_fullscreen() { return false; }
void display_set_fullscreen(bool) {}
void display_set_window_height(int) {}
int display_max_window_height() { return 1080; }
void display_window(const uint8_t*, int, int, int) {}
void display_present_gpu() {}
void display_ensure_window() {}
#include <chrono>
// testing without a window: NMCII_AUTOENTER=<ms> holds Enter for 300 ms out of every <ms>
void input_keys(uint8_t* dik) {
    memset(dik, 0, 256);
    if (const char* kr = getenv("NMCII_KEYRANGE")) { int lo = 0, hi = 0; sscanf(kr, "%x-%x", &lo, &hi); for (int k = lo; k <= hi && k < 256; k++) dik[k] = 0x80; return; }
    if (const char* sq = getenv("NMCII_KEYSEQ")) {   // "start_flip:dik:hold_flips,..." (dik in hex), for scripted tests
        extern uint64_t g_flips;
        long now = (long)g_flips;
        const char* p = sq; long st, hd; unsigned kk; int n;
        static long polls[64]; int ei = 0;   // a key is let go after 3000 reads even if no frame comes (the game can wait for the release without flipping)
        while (sscanf(p, "%ld:%x:%ld%n", &st, &kk, &hd, &n) == 3) { if (now >= st && now < st + hd && kk < 256 && ei < 64 && polls[ei]++ < 3000) dik[kk] = 0x80; ei++; p += n; if (*p == ',') p++; else break; }
        return;
    }
    const char* e = getenv("NMCII_AUTOENTER"); if (!e) return;
    static auto t0 = std::chrono::steady_clock::now();
    long ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(), per = atol(e);
    if (per > 300 && ms % per < 300) {
        static const uint8_t cand[] = {0x1C,0x39,0x2C,0x2D,0x1E,0x1F,0x20,0x2E,0x2A,0x36,0x1D,0x38,0x9C,0x0F,0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19};
        int k = getenv("NMCII_AUTOKEYS") ? cand[(ms / per) % sizeof cand] : 0x1C;
        static int lastk = -1; if (k != lastk) { fprintf(stderr, "[autokey] dik %02x\n", k); lastk = k; }
        dik[k] = 0x80;
    }
}
#endif
