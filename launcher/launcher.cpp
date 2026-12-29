// NC2 launcher - picks the folder with your game disc, builds the game for this PC (Install) and starts it (Play).
// Plain Win32 + GDI. The pictures are compiled into the program. Nothing from the game is in here: it only points at a disc image you already own.
//
// Layout it creates (next to the zip you downloaded):
//   NMCII\NMCII Launcher.exe     this program (the Play shortcut starts it)
//   NMCII\bin\nmcii.exe          the game, built for this PC          NMCII\game\disc, memory.bin   your game's files, unpacked
//   NMCII\save  logs  screenshots   display.cfg  input.cfg  launcher.ini
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <objbase.h>
#include <shobjidl.h>
#include <algorithm>
using std::min; using std::max;
#include <gdiplus.h>
#include <atomic>
#include <string>
#include <vector>
#include <cstdio>
#include <cmath>
#include "ninjagen.h"
#include "batpath.h"

typedef std::wstring ws;

// ------------------------------------------------------------------ the pictures (compiled in with .incbin)
#define INCBIN(name, file) \
    __asm__(".section .rdata,\"dr\"\n.balign 16\n.global " #name "\n" #name ":\n.incbin \"" file "\"\n.global " #name "_end\n" #name "_end:\n.byte 0\n.text\n"); \
    extern "C" const unsigned char name[], name##_end[];
INCBIN(art_sky, "art/sky.png")
INCBIN(art_front, "art/front.png")
INCBIN(art_clouds_near, "art/clouds_near.png")
INCBIN(art_clouds_far, "art/clouds_far.png")
INCBIN(art_fog_near, "art/fog_near.png")
INCBIN(art_fog_far, "art/fog_far.png")
INCBIN(art_bat0, "art/bat0.png")
INCBIN(art_bat1, "art/bat1.png")
INCBIN(art_bat2, "art/bat2.png")
INCBIN(art_overlay, "art/overlay.png")

static const wchar_t* LAUNCHER_VERSION = L"n6 launcher6";     // shown top left: change it with each launcher patch
static const wchar_t* GAME_VERSION = L"0.7.1";                 // the release number of the game build
static const int SW = 960, SH = 540;          // the window's picture area: the art is made at exactly this size
enum { WM_LOGTEXT = WM_APP + 1, WM_STATUS, WM_FINISHED };

// ------------------------------------------------------------------ small helpers
static ws join(const ws& a, const ws& b) { if (a.empty()) return b; return (a.back() == L'\\' || a.back() == L'/') ? a + b : a + L"\\" + b; }
static bool exists(const ws& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static bool isDir(const ws& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
static ws parentOf(const ws& p) { size_t k = p.find_last_of(L"\\/"); return k == ws::npos ? ws() : p.substr(0, k); }
static ws nameOf(const ws& p) { size_t k = p.find_last_of(L"\\/"); return k == ws::npos ? p : p.substr(k + 1); }
static ws lower(ws s) { for (auto& c : s) c = (wchar_t)towlower(c); return s; }
static void makeDirs(const ws& p) { if (p.size() < 3 || isDir(p)) return; makeDirs(parentOf(p)); CreateDirectoryW(p.c_str(), nullptr); }
static ws u8w(const std::string& u) { if (u.empty()) return ws(); int n = MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), nullptr, 0); ws w(n, L'\0'); MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), &w[0], n); return w; }
static std::string w8u(const ws& w) { if (w.empty()) return std::string(); int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr); std::string u(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &u[0], n, nullptr, nullptr); return u; }
static ws crlf(const ws& in) { ws o; for (size_t i = 0; i < in.size(); i++) { if (in[i] == L'\n' && (i == 0 || in[i - 1] != L'\r')) o += L'\r'; o += in[i]; } return o; }
static ws envVar(const wchar_t* n) { wchar_t b[4096]; DWORD k = GetEnvironmentVariableW(n, b, 4096); return k && k < 4096 ? ws(b) : ws(); }
static ws q(const ws& p) { return L"\"" + p + L"\""; }

// copy a whole folder (used for the runtime source). Returns false when something could not be copied.
static bool copyTree(const ws& from, const ws& to) {
    makeDirs(to); WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(join(from, L"*").c_str(), &fd); if (h == INVALID_HANDLE_VALUE) return false; bool ok = true;
    do {
        ws n = fd.cFileName; if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (!copyTree(join(from, n), join(to, n))) ok = false; }
        else if (!CopyFileW(join(from, n).c_str(), join(to, n).c_str(), FALSE)) ok = false;
    } while (FindNextFileW(h, &fd));
    FindClose(h); return ok;
}
// delete a folder and everything in it (only ever used on the work folder the installer made itself)
static void removeTree(const ws& dir) {
    if (dir.size() < 8 || !isDir(dir)) return;
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(join(dir, L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do { ws n = fd.cFileName; if (n == L"." || n == L"..") continue; ws p = join(dir, n);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) { if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(p.c_str()); else DeleteFileW(p.c_str()); continue; }   // a link: remove the link, never what it points to
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) removeTree(p); else { SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL); DeleteFileW(p.c_str()); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}
// the files in a folder matching a pattern, names only
static std::vector<ws> listFiles(const ws& dir, const wchar_t* pat) {
    std::vector<ws> v; WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(join(dir, pat).c_str(), &fd); if (h == INVALID_HANDLE_VALUE) return v;
    do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) v.push_back(fd.cFileName); } while (FindNextFileW(h, &fd));
    FindClose(h); std::sort(v.begin(), v.end()); return v;
}
// looks for a .gdi file in a folder (up to 3 folders deep), or accepts the path of the .gdi file itself
static ws findGdi(const ws& path, int depth = 0) {
    if (path.empty()) return ws();
    if (!isDir(path)) return (exists(path) && lower(path).size() > 4 && lower(path).substr(lower(path).size() - 4) == L".gdi") ? path : ws();
    for (auto& f : listFiles(path, L"*.gdi")) return join(path, f);
    if (depth >= 3) return ws();
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(join(path, L"*").c_str(), &fd); if (h == INVALID_HANDLE_VALUE) return ws();
    std::vector<ws> subs; do { ws n = fd.cFileName; if (n != L"." && n != L".." && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) subs.push_back(n); } while (FindNextFileW(h, &fd));
    FindClose(h);
    for (auto& s : subs) { ws r = findGdi(join(path, s), depth + 1); if (!r.empty()) return r; }
    return ws();
}

// ------------------------------------------------------------------ where things are
static HINSTANCE g_inst; static HWND g_wnd, g_edit, g_log;
static ws g_exePath, g_exeDir;         // this program
static ws g_root;                      // the folder the zip was unzipped in: NMCII is made here
static ws g_game;                      // <root>\NMCII
static ws g_tools;                     // the setup folder's tools (compiler, translator ...); empty when running from the installed folder
static ws g_setupDir;                  // the unzipped setup folder (removed after a good install)
static bool g_setupMode = false;

static ws gameExe() { return join(join(g_game, L"bin"), L"nmcii.exe"); }
static bool installed() { return exists(gameExe()) && exists(join(join(g_game, L"game"), L"memory.bin")); }

static void findPlaces() {
    wchar_t b[MAX_PATH * 2]; GetModuleFileNameW(nullptr, b, MAX_PATH * 2); g_exePath = b; g_exeDir = parentOf(g_exePath);
    if (isDir(join(g_exeDir, L"tools")) && exists(join(join(join(g_exeDir, L"tools"), L"toolchain"), L"bin"))) {      // the unzipped setup folder
        g_setupMode = true; g_setupDir = g_exeDir; g_tools = join(g_exeDir, L"tools");
        ws par = parentOf(g_setupDir);
        // unzipping with "Extract All" makes NMCII-Setup\NMCII-Setup: use the folder the zip is in
        g_root = (lower(nameOf(par)) == lower(nameOf(g_setupDir)) && !parentOf(par).empty()) ? parentOf(par) : par;
        g_game = join(g_root, L"NMCII");
    } else if (exists(join(join(g_exeDir, L"bin"), L"nmcii.exe"))) {      // the installed folder
        g_game = g_exeDir; g_root = parentOf(g_exeDir);
    } else { g_root = g_exeDir; g_game = join(g_exeDir, L"NMCII"); g_tools = join(g_exeDir, L"tools"); }
}

// ------------------------------------------------------------------ pictures
struct Layer { HBITMAP bmp = nullptr; int w = 0, h = 0; };
static Layer L_sky, L_front, L_cn, L_cf, L_fn, L_ff, L_bat[3], L_ov;
static HDC g_srcDC, g_mem; static HBITMAP g_back; static void* g_backBits;
static ULONG_PTR g_gdipTok;

static bool loadLayer(Layer& L, const unsigned char* a, const unsigned char* b) {
    IStream* s = SHCreateMemStream(a, (UINT)(b - a)); if (!s) return false;
    Gdiplus::Bitmap* bm = Gdiplus::Bitmap::FromStream(s); s->Release();
    if (!bm || bm->GetLastStatus() != Gdiplus::Ok) { delete bm; return false; }
    int w = (int)bm->GetWidth(), h = (int)bm->GetHeight();
    BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr; HBITMAP hb = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0); if (!hb) { delete bm; return false; }
    Gdiplus::BitmapData d; Gdiplus::Rect r(0, 0, w, h);
    if (bm->LockBits(&r, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &d) != Gdiplus::Ok) { DeleteObject(hb); delete bm; return false; }     // premultiplied, as AlphaBlend wants it
    for (int y = 0; y < h; y++) memcpy((char*)bits + (size_t)y * w * 4, (char*)d.Scan0 + (size_t)y * d.Stride, (size_t)w * 4);
    bm->UnlockBits(&d); delete bm; L.bmp = hb; L.w = w; L.h = h; return true;
}
static bool loadAll() {
    return loadLayer(L_sky, art_sky, art_sky_end) && loadLayer(L_front, art_front, art_front_end) && loadLayer(L_cn, art_clouds_near, art_clouds_near_end) && loadLayer(L_cf, art_clouds_far, art_clouds_far_end)
        && loadLayer(L_fn, art_fog_near, art_fog_near_end) && loadLayer(L_ff, art_fog_far, art_fog_far_end) && loadLayer(L_bat[0], art_bat0, art_bat0_end) && loadLayer(L_bat[1], art_bat1, art_bat1_end)
        && loadLayer(L_bat[2], art_bat2, art_bat2_end) && loadLayer(L_ov, art_overlay, art_overlay_end);
}
static void blend(const Layer& L, int x, int y, int w = -1, int h = -1) {
    if (!L.bmp) return; if (w < 0) w = L.w; if (h < 0) h = L.h; if (x >= SW || y >= SH || x + w <= 0 || y + h <= 0) return;
    HGDIOBJ old = SelectObject(g_srcDC, L.bmp); BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    AlphaBlend(g_mem, x, y, w, h, g_srcDC, 0, 0, L.w, L.h, bf); SelectObject(g_srcDC, old);
}
// a strip that repeats sideways and drifts left at "speed" pixels a second
static void strip(const Layer& L, double t, double speed, int y) { double o = fmod(t * speed, (double)L.w); blend(L, (int)-o, y); blend(L, (int)(L.w - o), y); }
// a see-through dark rectangle (for the panels)
static void shade(int x, int y, int w, int h, int a, int r = 6, int g = 3, int b = 10) {
    static HBITMAP px = nullptr; static void* bits = nullptr;
    if (!px) { BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = 1; bi.bmiHeader.biHeight = -1; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB; px = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0); }
    if (!px) return; *(DWORD*)bits = ((DWORD)a << 24) | ((DWORD)(r * a / 255) << 16) | ((DWORD)(g * a / 255) << 8) | (DWORD)(b * a / 255);
    HGDIOBJ old = SelectObject(g_srcDC, px); BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA }; AlphaBlend(g_mem, x, y, w, h, g_srcDC, 0, 0, 1, 1, bf); SelectObject(g_srcDC, old);
}

// ------------------------------------------------------------------ state
enum Mode { M_IDLE, M_INSTALLING };
static std::atomic<int> g_mode(M_IDLE), g_pct(0), g_cancel(0);
static ws g_status = L"Choose the folder that holds your game disc, then press Install.";
static bool g_statusBad = false, g_showLog = false;
static HFONT f_title, f_sub, f_ui, f_small, f_btn, f_log;
static HBRUSH g_editBrush;
static HANDLE g_child = nullptr;         // the program the installer is running right now
static HANDLE g_thread = nullptr;
static ws g_gdi;                         // the .gdi file found in the chosen folder

struct Btn { RECT r; const wchar_t* text; };
static Btn B_browse = {{610, 414, 700, 448}, L"Browse..."}, B_install = {{716, 414, 816, 448}, L"Install"}, B_play = {{828, 414, 920, 448}, L"Play"}, B_details = {{836, 486, 920, 506}, L"Details"};
static const Btn* g_hot = nullptr; static const Btn* g_down = nullptr;
static bool btnEnabled(const Btn* b) {
    bool busy = g_mode == M_INSTALLING;
    if (b == &B_browse) return !busy && g_setupMode;
    if (b == &B_install) return !busy && g_setupMode;
    if (b == &B_play) return !busy && installed();
    return true;
}
static void setStatus(const ws& s, bool bad = false) { g_status = s; g_statusBad = bad; }

// ------------------------------------------------------------------ drawing
static void textAt(const ws& s, int x, int y, int w, int h, HFONT f, COLORREF c, UINT fmt = DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS) {
    RECT r = {x, y, x + w, y + h}; SelectObject(g_mem, f); SetTextColor(g_mem, c); DrawTextW(g_mem, s.c_str(), -1, &r, fmt);
}
static void drawButton(const Btn& b) {
    bool en = btnEnabled(&b), hot = (g_hot == &b) && en, dn = (g_down == &b) && en;
    int x = b.r.left, y = b.r.top, w = b.r.right - b.r.left, h = b.r.bottom - b.r.top;
    if (&b == &B_details) { textAt(g_showLog ? L"Hide log" : L"Details", x, y, w, h, f_small, hot ? RGB(240, 200, 170) : RGB(170, 140, 130), DT_RIGHT | DT_SINGLELINE | DT_VCENTER); return; }
    int a = en ? (dn ? 235 : hot ? 215 : 190) : 120; shade(x, y, w, h, a, dn ? 90 : hot ? 70 : 36, dn ? 22 : 14, dn ? 26 : 22);
    HPEN pen = CreatePen(PS_SOLID, 1, en ? (hot ? RGB(236, 96, 80) : RGB(170, 56, 52)) : RGB(70, 52, 58)); HGDIOBJ op = SelectObject(g_mem, pen), ob = SelectObject(g_mem, GetStockObject(NULL_BRUSH));
    Rectangle(g_mem, x, y, x + w, y + h); SelectObject(g_mem, op); SelectObject(g_mem, ob); DeleteObject(pen);
    textAt(b.text, x, y + (dn ? 1 : 0), w, h, f_btn, en ? RGB(244, 226, 214) : RGB(110, 96, 100), DT_CENTER | DT_SINGLELINE | DT_VCENTER);
}
static void render(double t) {
    // the scene, back to front: sky, slow far clouds, nearer clouds, the street and trees, fog, the bat
    blend(L_sky, 0, 0); strip(L_cf, t, 5, -10); strip(L_cn, t, 11, -40); blend(L_front, 0, 0); strip(L_ff, t, 9, 300); strip(L_fn, t, 16, 330);
    double tt = fmod(t, 12.0);                              // the bat flies for about 8 s out of every 12
    if (tt < (BAT_N - 1) / 60.0) {
        int k = (int)(tt * 60); float x = BAT_P[k][0], y = BAT_P[k][1], s = BAT_P[k][2], wp = BAT_P[k][3];
        static const int seq[4] = {0, 1, 2, 1}; const Layer& b = L_bat[seq[(int)(wp * 2) % 4]];
        int bw = max(8, (int)(b.w * s * 0.6f)), bh = max(5, (int)(b.h * s * 0.6f)); blend(b, (int)(x - bw / 2), (int)(y - bh / 2), bw, bh);
    }
    blend(L_ov, 0, 0);                                      // vignette and the dark band under the controls
    // versions, top left
    textAt(ws(L"launcher: ") + LAUNCHER_VERSION, 14, 6, 400, 16, f_small, RGB(176, 146, 138), DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    textAt(ws(L"game: ") + GAME_VERSION, 14, 22, 400, 16, f_small, RGB(176, 146, 138), DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    // title
    textAt(L"NC2", 38, 32, 400, 80, f_title, RGB(120, 20, 22), DT_LEFT | DT_SINGLELINE | DT_VCENTER); textAt(L"NC2", 36, 30, 400, 80, f_title, RGB(238, 214, 196), DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    textAt(L"a native Windows build, made on your PC from your own game disc", 40, 106, 700, 24, f_sub, RGB(206, 168, 150));
    // controls area
    textAt(L"Your game folder  (the folder that holds your disc image, the .gdi file)", 40, 389, 700, 20, f_small, RGB(214, 188, 172));
    shade(40, 414, 560, 34, 170, 8, 4, 12);
    { HPEN pen = CreatePen(PS_SOLID, 1, RGB(110, 46, 50)); HGDIOBJ op = SelectObject(g_mem, pen), ob = SelectObject(g_mem, GetStockObject(NULL_BRUSH)); Rectangle(g_mem, 40, 414, 600, 448); SelectObject(g_mem, op); SelectObject(g_mem, ob); DeleteObject(pen); }
    drawButton(B_browse); drawButton(B_install); drawButton(B_play); drawButton(B_details);
    // progress bar (blood red) and status
    { const int bx = 40, by = 462, bw = 880, bh = 16;
      shade(bx - 1, by - 1, bw + 2, bh + 2, 200, 4, 2, 6);
      int pct = g_pct; int w = bw * min(pct, 100) / 100;
      if (w > 0) {
          shade(bx, by, w, bh, 255, 112, 6, 12);                     // deep blood
          shade(bx, by + 1, w, bh / 2 - 1, 120, 214, 28, 34);        // wet highlight along the top
          shade(bx, by + bh - 4, w, 4, 110, 40, 0, 4);               // darker underside
          double ph = fmod(t * 140.0, (double)(w + 120)) - 60;       // a slow shine that slides along the filled part
          int sx = max(bx, bx + (int)ph - 30), ex = min(bx + w, bx + (int)ph + 30); if (ex > sx) shade(sx, by + 2, ex - sx, bh - 6, 70, 255, 120, 110);
          shade(bx + max(0, w - 3), by, min(3, w), bh, 200, 255, 60, 60);   // the leading edge
      }
      wchar_t p[16]; swprintf(p, 16, L"%d%%", min(pct, 100));
      if (g_mode == M_INSTALLING || pct > 0) { textAt(p, bx + 1, by + 1, bw, bh, f_small, RGB(10, 0, 0), DT_CENTER | DT_SINGLELINE | DT_VCENTER); textAt(p, bx, by, bw, bh, f_small, RGB(250, 226, 218), DT_CENTER | DT_SINGLELINE | DT_VCENTER); }
    }
    textAt(g_status, 40, 486, 780, 22, f_ui, g_statusBad ? RGB(255, 130, 110) : RGB(226, 206, 192));
}
static double nowSec() { static LARGE_INTEGER f, s; if (!f.QuadPart) { QueryPerformanceFrequency(&f); QueryPerformanceCounter(&s); } LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)(c.QuadPart - s.QuadPart) / (double)f.QuadPart; }
static void paintWindow(HDC dc) { BitBlt(dc, 0, 0, SW, SH, g_mem, 0, 0, SRCCOPY); }
static void tick() { render(nowSec()); HDC dc = GetDC(g_wnd); paintWindow(dc); ReleaseDC(g_wnd, dc); }

// ------------------------------------------------------------------ the install pipeline
// Every step is a program run with no window; its messages go to the log box and to logs\install.log.
// The build runs with a clean environment: only the bundled compiler and ninja are on PATH, so nothing installed on this PC can be picked up.
struct Step { ws title; ws cmd; ws cwd; int p0, p1; bool ninja; bool hooks; };
static std::vector<wchar_t> g_env;
static ws g_work, g_cxxDir, g_ninjaDir;

static void emit(FILE* lf, const ws& text) {
    PostMessageW(g_wnd, WM_LOGTEXT, 0, (LPARAM) new ws(crlf(text)));
    if (lf) { std::string u = w8u(text); fwrite(u.data(), 1, u.size(), lf); fflush(lf); }
}
static void makeEnv(const ws& cxxDir, const ws& ninjaDir, bool hooks) {
    ws sys = envVar(L"SystemRoot"); if (sys.empty()) sys = L"C:\\Windows";
    std::vector<ws> kv = {L"SystemRoot=" + sys, L"windir=" + sys, L"COMSPEC=" + join(join(sys, L"System32"), L"cmd.exe"), L"TEMP=" + envVar(L"TEMP"), L"TMP=" + envVar(L"TMP"), L"PATH=" + cxxDir + L";" + ninjaDir + L";" + join(sys, L"System32") + L";" + sys, L"USERPROFILE=" + envVar(L"USERPROFILE")};
    if (hooks) kv.push_back(L"LIFT_HOOKS=d6a04,d663c");       // the translator's two hook points for this game
    g_env.clear(); for (auto& e : kv) { g_env.insert(g_env.end(), e.begin(), e.end()); g_env.push_back(0); } g_env.push_back(0);
}
// runs one step. Returns its exit code (97 = stopped by the user, 98 = could not start)
static DWORD runStep(const Step& st, FILE* lf) {
    SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE }; HANDLE rd = nullptr, wr = nullptr; DWORD code = 98;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return code;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si = {}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE; si.hStdOutput = wr; si.hStdError = wr; si.hStdInput = nullptr;
    PROCESS_INFORMATION pi = {}; std::vector<wchar_t> c(st.cmd.begin(), st.cmd.end()); c.push_back(0);
    makeEnv(g_cxxDir, g_ninjaDir, st.hooks);
    if (CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, g_env.data(), st.cwd.c_str(), &si, &pi)) {
        CloseHandle(wr); wr = nullptr; CloseHandle(pi.hThread); g_child = pi.hProcess;
        std::string pend; char buf[4096]; double creep = st.p0; bool stopped = false;
        auto lines = [&](bool all) {
            for (;;) {
                size_t k = pend.find('\n'); if (k == std::string::npos) { if (all && !pend.empty()) { k = pend.size(); } else break; }
                std::string ln = pend.substr(0, k); pend.erase(0, min(pend.size(), k + 1)); while (!ln.empty() && (ln.back() == '\r')) ln.pop_back();
                if (ln.empty()) continue; emit(lf, u8w(ln) + L"\n");
                int n = 0, N = 0; if (st.ninja && ln[0] == '[' && sscanf(ln.c_str(), "[%d/%d]", &n, &N) == 2 && N > 0) g_pct = st.p0 + (st.p1 - st.p0) * n / N;
            }
        };
        for (;;) {
            DWORD w = WaitForSingleObject(pi.hProcess, 300); DWORD got = 0, avail = 0;
            while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail) { if (!ReadFile(rd, buf, min<DWORD>(avail, sizeof buf), &got, nullptr) || !got) break; pend.append(buf, got); }
            lines(false);
            if (!st.ninja && creep < st.p1 - 1) { creep += 0.08; g_pct = (int)creep; }       // a step without a count: crawl forward so the bar shows it is alive
            if (g_cancel) { TerminateProcess(pi.hProcess, 1); stopped = true; }
            if (w == WAIT_OBJECT_0 || stopped) break;
        }
        { DWORD got = 0, avail = 0; while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail) { if (!ReadFile(rd, buf, min<DWORD>(avail, sizeof buf), &got, nullptr) || !got) break; pend.append(buf, got); } lines(true); }
        if (stopped) code = 97; else GetExitCodeProcess(pi.hProcess, &code);
        g_child = nullptr; CloseHandle(pi.hProcess);
    } else { emit(lf, L"Could not start: " + st.cmd + L"\n"); CloseHandle(wr); }
    CloseHandle(rd); return code;
}

static bool makeShortcut(const ws& file, const ws& target, const ws& args, const ws& dir, const ws& desc) {
    IShellLinkW* sl = nullptr; bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl)) && sl) {
        sl->SetPath(target.c_str()); sl->SetArguments(args.c_str()); sl->SetWorkingDirectory(dir.c_str()); sl->SetDescription(desc.c_str()); sl->SetIconLocation(target.c_str(), 0);
        IPersistFile* pf = nullptr; if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf)) && pf) { ok = SUCCEEDED(pf->Save(file.c_str(), TRUE)); pf->Release(); }
        sl->Release();
    }
    return ok;
}
static ws iniPath() { return installed() || !g_setupMode ? join(g_game, L"launcher.ini") : join(g_exeDir, L"launcher.ini"); }

// The game plays some of its sound as CD audio tracks. Copy them from the disc image the player chose into the install (game\cdaudio\trackNN.raw), on this PC only,
// so the game no longer needs the disc folder to play. Returns the number of tracks copied (-1 = the .gdi could not be read).
static int copyCdAudio(const ws& gdiFile, const ws& outDir, FILE* lf) {
    FILE* f = _wfopen(gdiFile.c_str(), L"rb"); if (!f) return -1;
    ws folder = parentOf(gdiFile); makeDirs(outDir); char line[512]; int first = 1, n = 0, bad = 0;
    while (fgets(line, sizeof line, f)) {
        if (first) { first = 0; continue; }
        int num = 0, type = 0, sector = 0; long lba = 0, off = 0; char fn[400] = {};
        if (sscanf(line, "%d %ld %d %d \"%399[^\"]\" %ld", &num, &lba, &type, &sector, fn, &off) < 5 || type != 0) continue;
        wchar_t nm[32]; swprintf(nm, 32, L"track%02d.raw", num);
        if (CopyFileW(join(folder, u8w(fn)).c_str(), join(outDir, nm).c_str(), FALSE)) n++; else { bad++; emit(lf, L"Could not copy CD audio track " + std::to_wstring(num) + L"\n"); }
        if (g_cancel) break;
    }
    fclose(f); emit(lf, L"CD audio: " + std::to_wstring(n) + L" tracks copied, " + std::to_wstring(bad) + L" failed.\n");
    return n;
}

static DWORD WINAPI installThread(LPVOID) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    makeDirs(join(g_game, L"logs")); FILE* lf = _wfopen(join(join(g_game, L"logs"), L"install.log").c_str(), L"wb");
    bool ok = false; ws why;
    auto stage = [&](const ws& s) { PostMessageW(g_wnd, WM_STATUS, 0, (LPARAM) new ws(s)); emit(lf, L"\n== " + s + L"\n"); };
    auto tool = [&](const wchar_t* n) { return join(g_tools, n); };
    const ws recomp = tool(L"nmcii-recomp.exe"), ce = tool(L"ce_extract.exe"), lift = tool(L"lift.exe"), ninja = tool(L"ninja.exe");
    const ws disc = join(join(g_game, L"game"), L"disc"), work = join(g_game, L"work"), mod = join(join(join(join(work, L"ce"), L"modules"), L"NC2_WCE.exe"), L"memory.bin");
    g_work = work; g_cxxDir = join(join(g_tools, L"toolchain"), L"bin"); g_ninjaDir = g_tools;
    do {
        emit(lf, L"NC2 install\nDisc image: " + g_gdi + L"\nInstalling to: " + g_game + L"\n");
        removeTree(work); for (const wchar_t* d : {L"game", L"bin", L"save", L"screenshots", L"work"}) makeDirs(join(g_game, d)); makeDirs(disc);
        struct S { const wchar_t* title; ws cmd; ws cwd; int a, b; bool ninja, hooks; };
        std::vector<S> steps = {
            {L"Unpacking your game disc (a few minutes)...", q(recomp) + L" " + q(g_gdi) + L" " + q(disc), g_game, 2, 30, false, false},
            {L"Opening the game image...", q(ce) + L" " + q(join(disc, L"0WINCEOS.BIN")) + L" " + q(join(work, L"ce")), g_game, 30, 36, false, false},
            {L"Translating the game code (a few minutes)...", q(lift) + L" " + q(mod) + L" " + q(join(join(join(join(work, L"ce"), L"modules"), L"NC2_WCE.exe"), L"functions.txt")) + L" 10000 1000 e9000 " + q(join(work, L"gen")) + L" " + q(join(join(work, L"ce"), L"imports.txt")) + L" NC2_WCE.exe", g_game, 36, 50, false, true},
        };
        for (size_t i = 0; i < steps.size() && !g_cancel; i++) {
            stage(steps[i].title); Step st = {steps[i].title, steps[i].cmd, steps[i].cwd, steps[i].a, steps[i].b, steps[i].ninja, steps[i].hooks};
            DWORD rc = runStep(st, lf); g_pct = steps[i].b;
            if (rc == 97) { why = L"Stopped."; break; }
            if (rc != 0) { why = L"A step did not finish (code " + std::to_wstring(rc) + L")."; break; }
            if (i == 0 && !exists(join(disc, L"0WINCEOS.BIN"))) { why = L"That does not look like the right disc: the game's main file was not found in it."; break; }
            if (i == 1 && !exists(mod)) { why = L"The game's program was not found inside the disc image."; break; }
            if (i == 2 && !exists(join(join(work, L"gen"), L"table.cpp"))) { why = L"The translator made no output."; break; }
        }
        if (!why.empty() || g_cancel) break;
        stage(L"Copying the game's CD sound tracks...");
        if (copyCdAudio(g_gdi, join(join(g_game, L"game"), L"cdaudio"), lf) <= 0) emit(lf, L"No CD audio was copied: the game will look for it in the disc folder instead.\n");      // not fatal
        if (g_cancel) { why = L"Stopped."; break; }
        stage(L"Preparing the build...");
        if (!copyTree(join(join(g_tools, L"source"), L"runtime"), join(work, L"src"))) { why = L"Could not copy the game runtime into the work folder."; break; }
        std::vector<std::string> rt, gen;
        for (auto& f : listFiles(join(work, L"src"), L"*.cpp")) rt.push_back(w8u(f));
        for (auto& f : listFiles(join(work, L"gen"), L"lift_*.cpp")) gen.push_back(w8u(f));
        gen.push_back("table.cpp"); gen.push_back("imports.cpp");
        bool haveIcon = false;      // the game's axe icon: compiled here first, so a problem with it can never stop the build
        if (exists(join(join(work, L"src"), L"nmcii.rc")) && exists(join(join(work, L"src"), L"nmcii.ico"))) {
            CreateDirectoryW(join(work, L"obj").c_str(), nullptr);
            Step ist = {L"icon", q(join(g_cxxDir, L"llvm-windres.exe")) + L" -I src src\\nmcii.rc -O coff -o obj\\nmcii_res.o", work, 49, 50, false, false};
            DWORD irc = runStep(ist, lf);
            haveIcon = (irc == 0 && exists(join(join(work, L"obj"), L"nmcii_res.o")));
            emit(lf, haveIcon ? L"Game icon ready.\n" : L"The game icon could not be added: the game will have the plain icon.\n");
        }
        if (g_cancel) { why = L"Stopped."; break; }
        { std::string nt = ninja_text(rt, gen, haveIcon); FILE* nf = _wfopen(join(work, L"build.ninja").c_str(), L"wb"); if (!nf) { why = L"Could not write the build file."; break; } fwrite(nt.data(), 1, nt.size(), nf); fclose(nf); }
        emit(lf, L"Build file written: " + std::to_wstring(rt.size()) + L" runtime files and " + std::to_wstring(gen.size()) + L" translated files.\n");
        stage(L"Building the game (10 to 30 minutes)...");
        DWORD rc = 1;
        for (int tries = 1; tries <= 3 && !g_cancel; tries++) {       // the compiler can crash now and then on one file: ninja carries on where it stopped
            Step st = {L"build", q(ninja) + L" -f build.ninja", work, 50, 96, true, false}; rc = runStep(st, lf);
            if (rc == 0 || rc == 97) break; emit(lf, L"\nThe build stopped (code " + std::to_wstring(rc) + L"). Trying again...\n");
        }
        if (g_cancel || rc == 97) { why = L"Stopped."; break; }
        if (rc != 0 || !exists(join(work, L"nmcii.exe"))) { why = L"The build did not finish. Open the log (Details) or send logs\\install.log."; break; }
        g_pct = 97; stage(L"Putting the game together...");
        bool c1 = CopyFileW(join(work, L"nmcii.exe").c_str(), gameExe().c_str(), FALSE);
        bool c2 = CopyFileW(mod.c_str(), join(join(g_game, L"game"), L"memory.bin").c_str(), FALSE);
        if (!c1 || !c2) { why = L"Could not copy the finished game into " + g_game + L"."; break; }
        CopyFileW(tool(L"SDL2.dll").c_str(), join(join(g_game, L"bin"), L"SDL2.dll").c_str(), FALSE);
        for (const ws& lic : {join(join(g_tools, L"licenses"), L"SDL2-LICENSE.txt"), join(join(join(join(g_tools, L"source"), L"runtime"), L"third_party"), L"SDL2-LICENSE.txt")}) if (exists(lic)) { CopyFileW(lic.c_str(), join(join(g_game, L"bin"), L"SDL2-LICENSE.txt").c_str(), FALSE); break; }
        if (!exists(join(g_game, L"input.cfg"))) CopyFileW(join(join(g_tools, L"defaults"), L"input.cfg").c_str(), join(g_game, L"input.cfg").c_str(), TRUE);
        for (const wchar_t* f : {L"README.txt", L"LICENSE", L"NOTICE.md"}) if (exists(join(g_setupDir, f))) CopyFileW(join(g_setupDir, f).c_str(), join(g_game, f).c_str(), FALSE);
        if (isDir(join(g_tools, L"licenses"))) copyTree(join(g_tools, L"licenses"), join(g_game, L"licenses"));
        CopyFileW(g_exePath.c_str(), join(g_game, L"NMCII Launcher.exe").c_str(), FALSE);
        WritePrivateProfileStringW(L"launcher", L"GameFolder", g_gdi.c_str(), join(g_game, L"launcher.ini").c_str());
        stage(L"Tidying up..."); removeTree(work);
        { wchar_t desk[MAX_PATH] = {}; if (SHGetSpecialFolderPathW(nullptr, desk, CSIDL_DESKTOPDIRECTORY, FALSE) && desk[0]) makeShortcut(join(desk, L"NMCII.lnk"), join(g_game, L"NMCII Launcher.exe"), L"/play", g_game, L"Play NMCII"); }
        ok = true;
    } while (false);
    if (!ok && why.empty()) why = L"Stopped.";
    emit(lf, ok ? L"\nDone.\n" : L"\nFAILED: " + why + L"\n"); if (lf) fclose(lf);
    CoUninitialize();
    PostMessageW(g_wnd, WM_FINISHED, ok ? 1 : 0, (LPARAM) new ws(why));
    return 0;
}

// ------------------------------------------------------------------ play
static bool playGame() {
    if (!installed()) return false;
    ws game = join(g_game, L"game"); makeDirs(join(g_game, L"logs"));
    SetEnvironmentVariableW(L"NMCII_DISC", join(game, L"disc").c_str());
    SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE };
    HANDLE lf = CreateFileW(join(join(g_game, L"logs"), L"run.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW si = {}; si.cb = sizeof si; if (lf != INVALID_HANDLE_VALUE) { si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = lf; si.hStdError = lf; si.hStdInput = nullptr; }
    PROCESS_INFORMATION pi = {}; ws cmd = q(gameExe()) + L" " + q(join(game, L"memory.bin")); std::vector<wchar_t> c(cmd.begin(), cmd.end()); c.push_back(0);
    BOOL ok = CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, g_game.c_str(), &si, &pi);
    if (ok) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    if (lf != INVALID_HANDLE_VALUE) CloseHandle(lf);
    return ok != 0;
}

// ------------------------------------------------------------------ window
static ws editText() { wchar_t b[2048]; GetWindowTextW(g_edit, b, 2048); ws s = b; while (!s.empty() && (s.back() == L' ' || s.back() == L'"')) s.pop_back(); size_t a = 0; while (a < s.size() && (s[a] == L' ' || s[a] == L'"')) a++; return s.substr(a); }
static int CALLBACK browseCb(HWND h, UINT m, LPARAM, LPARAM d) { if (m == BFFM_INITIALIZED && d) SendMessageW(h, BFFM_SETSELECTIONW, TRUE, d); return 0; }
static void browse() {
    ws cur = editText(); if (!cur.empty() && !isDir(cur)) cur = parentOf(cur);
    wchar_t name[MAX_PATH] = {}; BROWSEINFOW bi = {}; bi.hwndOwner = g_wnd; bi.pszDisplayName = name; bi.lpszTitle = L"Choose the folder that holds your game disc image (the .gdi file)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX; bi.lpfn = browseCb; bi.lParam = cur.empty() ? 0 : (LPARAM)cur.c_str();
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi); if (!pidl) return;
    wchar_t path[MAX_PATH]; if (SHGetPathFromIDListW(pidl, path)) {
        SetWindowTextW(g_edit, path); ws g = findGdi(path);
        if (g.empty()) setStatus(L"No .gdi disc image was found in that folder.", true); else setStatus(L"Found: " + nameOf(g) + L"  -  press Install.");
    }
    CoTaskMemFree(pidl);
}
static void startInstall() {
    if (g_mode == M_INSTALLING) return;
    ws gdi = findGdi(editText());
    if (gdi.empty()) { setStatus(L"No .gdi disc image was found there. Choose the folder that holds your game's .gdi file.", true); return; }
    std::vector<ws> missing;
    for (const wchar_t* n : {L"nmcii-recomp.exe", L"ce_extract.exe", L"lift.exe", L"ninja.exe"}) if (!exists(join(g_tools, n))) missing.push_back(n);
    if (!exists(join(join(join(g_tools, L"toolchain"), L"bin"), L"clang++.exe"))) missing.push_back(L"toolchain\\bin\\clang++.exe");
    if (!exists(join(join(join(g_tools, L"source"), L"runtime"), L"host.cpp"))) missing.push_back(L"source\\runtime");
    if (!missing.empty()) { ws m = L"The setup folder is incomplete (missing in tools: "; for (size_t i = 0; i < missing.size(); i++) m += (i ? L", " : L"") + missing[i]; setStatus(m + L"). Unzip the download again.", true); return; }
    makeDirs(g_game); if (!isDir(g_game)) { setStatus(L"Could not create the folder " + g_game, true); return; }
    g_gdi = gdi; WritePrivateProfileStringW(L"launcher", L"GameFolder", editText().c_str(), join(g_exeDir, L"launcher.ini").c_str());
    SetWindowTextW(g_log, L""); g_cancel = 0; g_pct = 1; g_mode = M_INSTALLING; EnableWindow(g_edit, FALSE); setStatus(L"Starting..."); g_showLog = true; ShowWindow(g_log, SW_SHOW);
    g_thread = CreateThread(nullptr, 0, installThread, nullptr, 0, nullptr);
}
static void onFinished(bool ok, const ws& why) {
    g_mode = M_IDLE; if (g_thread) { WaitForSingleObject(g_thread, 3000); CloseHandle(g_thread); g_thread = nullptr; }
    if (!ok) { g_pct = 0; EnableWindow(g_edit, TRUE); setStatus(why.empty() ? L"The install stopped." : why, true); if (why != L"Stopped.") { g_showLog = true; ShowWindow(g_log, SW_SHOW); } return; }
    g_pct = 100; setStatus(L"Installed. There is a shortcut called NMCII on your desktop.");
    tick();
    MessageBoxW(g_wnd, L"Installed.\n\nA shortcut called NMCII is on your desktop, and the game is in the NMCII folder next to the download.\nThis setup folder will now remove itself.", L"NC2 launcher", MB_OK | MB_ICONINFORMATION);
    ShellExecuteW(nullptr, L"open", join(g_game, L"NMCII Launcher.exe").c_str(), nullptr, g_game.c_str(), SW_SHOWNORMAL);
    // remove the unzipped setup folder once this program has closed (only ever the folder this program runs from, and never one that holds the game)
    ws sd = g_setupDir, outer = parentOf(sd); bool safe = g_setupMode && sd.size() > 10 && lower(g_game).find(lower(sd) + L"\\") != 0 && lower(g_game) != lower(sd);
    if (safe) {
        ws c = L"cmd.exe /c ping -n 4 127.0.0.1 >nul & rmdir /s /q " + q(sd) + (lower(nameOf(outer)) == lower(nameOf(sd)) ? L" & rmdir " + q(outer) : L"");
        std::vector<wchar_t> cc(c.begin(), c.end()); cc.push_back(0); STARTUPINFOW si = {}; si.cb = sizeof si; PROCESS_INFORMATION pi = {};
        if (CreateProcessW(nullptr, cc.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, g_root.c_str(), &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    }
    DestroyWindow(g_wnd);
}
static const Btn* hit(int x, int y) { for (const Btn* b : {&B_browse, &B_install, &B_play, &B_details}) if (x >= b->r.left && x < b->r.right && y >= b->r.top && y < b->r.bottom) return b; return nullptr; }
static void click(const Btn* b) {
    if (!b || !btnEnabled(b)) return;
    if (b == &B_browse) browse(); else if (b == &B_install) startInstall();
    else if (b == &B_play) { if (playGame()) DestroyWindow(g_wnd); else setStatus(L"The game could not be started. See logs\\run.log.", true); }
    else if (b == &B_details) { g_showLog = !g_showLog; ShowWindow(g_log, g_showLog ? SW_SHOW : SW_HIDE); }
}
static HFONT mkfont(int h, int w, bool it, const wchar_t* face) { return CreateFontW(-h, 0, 0, 0, w, it, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face); }

static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        f_title = mkfont(74, FW_BOLD, true, L"Georgia"); f_sub = mkfont(18, FW_NORMAL, true, L"Georgia"); f_ui = mkfont(16, FW_NORMAL, false, L"Segoe UI"); f_small = mkfont(14, FW_NORMAL, false, L"Segoe UI");
        f_btn = mkfont(17, FW_SEMIBOLD, false, L"Segoe UI"); f_log = mkfont(14, FW_NORMAL, false, L"Consolas"); g_editBrush = CreateSolidBrush(RGB(16, 9, 20));
        g_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 46, 421, 548, 20, h, (HMENU)1, g_inst, nullptr); SendMessageW(g_edit, WM_SETFONT, (WPARAM)f_ui, TRUE);
        g_log = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 40, 246, 880, 130, h, (HMENU)2, g_inst, nullptr); SendMessageW(g_log, WM_SETFONT, (WPARAM)f_log, TRUE); SendMessageW(g_log, EM_SETLIMITTEXT, 400000, 0);
        SetTimer(h, 1, 33, nullptr); return 0; }
    case WM_TIMER: tick(); return 0;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); paintWindow(dc); EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE: { const Btn* b = hit((short)LOWORD(l), (short)HIWORD(l)); if (b != g_hot) { g_hot = b; TRACKMOUSEEVENT te = { sizeof te, TME_LEAVE, h, 0 }; TrackMouseEvent(&te); } return 0; }
    case WM_MOUSELEAVE: g_hot = nullptr; return 0;
    case WM_LBUTTONDOWN: { const Btn* b = hit((short)LOWORD(l), (short)HIWORD(l)); g_down = (b && btnEnabled(b)) ? b : nullptr; SetCapture(h); return 0; }
    case WM_LBUTTONUP: { const Btn* b = hit((short)LOWORD(l), (short)HIWORD(l)); const Btn* d = g_down; g_down = nullptr; ReleaseCapture(); if (b && b == d) click(b); return 0; }
    case WM_SETCURSOR: { POINT p; GetCursorPos(&p); ScreenToClient(h, &p); const Btn* b = hit(p.x, p.y); if (LOWORD(l) == HTCLIENT && b && btnEnabled(b)) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; } break; }
    case WM_CTLCOLOREDIT: case WM_CTLCOLORSTATIC: { HDC dc = (HDC)w; SetTextColor(dc, RGB(238, 220, 206)); SetBkColor(dc, RGB(16, 9, 20)); return (LRESULT)g_editBrush; }
    case WM_LOGTEXT: { ws* s = (ws*)l; int n = GetWindowTextLengthW(g_log); if (n > 300000) { SetWindowTextW(g_log, L""); n = 0; } SendMessageW(g_log, EM_SETSEL, n, n); SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)s->c_str()); delete s; return 0; }
    case WM_STATUS: { ws* s = (ws*)l; setStatus(*s); delete s; return 0; }
    case WM_FINISHED: { ws* s = (ws*)l; ws why = *s; delete s; onFinished(w != 0, why); return 0; }
    case WM_CLOSE:
        if (g_mode == M_INSTALLING) { if (MessageBoxW(h, L"The install is still running. Stop it and close?", L"NC2 launcher", MB_YESNO | MB_ICONQUESTION) != IDYES) return 0; g_cancel = 1; if (g_child) TerminateProcess(g_child, 1); if (g_thread) WaitForSingleObject(g_thread, 5000); }
        DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show) {
    g_inst = inst; SetProcessDPIAware(); findPlaces();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (wcsstr(GetCommandLineW(), L"/play")) { if (playGame()) return 0; }          // the desktop shortcut: start the game and go
    Gdiplus::GdiplusStartupInput gi; Gdiplus::GdiplusStartup(&g_gdipTok, &gi, nullptr);
    HDC scr = GetDC(nullptr); g_mem = CreateCompatibleDC(scr); g_srcDC = CreateCompatibleDC(scr);
    BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = SW; bi.bmiHeader.biHeight = -SH; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    g_back = CreateDIBSection(scr, &bi, DIB_RGB_COLORS, &g_backBits, nullptr, 0); ReleaseDC(nullptr, scr); SelectObject(g_mem, g_back); SetBkMode(g_mem, TRANSPARENT);
    if (!g_back || !loadAll()) { MessageBoxW(nullptr, L"The launcher's pictures could not be loaded.", L"NC2 launcher", MB_OK | MB_ICONERROR); return 1; }
    WNDCLASSEXW wc = { sizeof wc }; wc.lpfnWndProc = wndProc; wc.hInstance = inst; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.lpszClassName = L"NC2Launcher"; wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1)); wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN; RECT r = {0, 0, SW, SH}; AdjustWindowRect(&r, style, FALSE);
    int ww = r.right - r.left, wh = r.bottom - r.top, sx = (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, sy = (GetSystemMetrics(SM_CYSCREEN) - wh) / 2;
    g_wnd = CreateWindowExW(0, wc.lpszClassName, L"NC2 launcher", style, max(0, sx), max(0, sy), ww, wh, nullptr, nullptr, inst, nullptr);
    if (!g_wnd) return 1;
    // start state
    ws saved; { wchar_t b[2048] = {}; GetPrivateProfileStringW(L"launcher", L"GameFolder", L"", b, 2048, iniPath().c_str()); saved = b; }
    if (installed()) { setStatus(L"Installed. Press Play."); SetWindowTextW(g_edit, saved.c_str()); if (!g_setupMode) EnableWindow(g_edit, FALSE); else setStatus(L"NC2 is already installed next to this download. Press Play, or Install to reinstall (your saves are kept)."); }
    else if (!g_setupMode) { setStatus(L"This folder has no installed game. Run the launcher from the setup folder to install.", true); EnableWindow(g_edit, FALSE); }
    else if (!saved.empty()) { SetWindowTextW(g_edit, saved.c_str()); ws g = findGdi(saved); if (!g.empty()) setStatus(L"Found: " + nameOf(g) + L"  -  press Install."); }
    ShowWindow(g_wnd, show); UpdateWindow(g_wnd); tick();
    MSG msg; while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    Gdiplus::GdiplusShutdown(g_gdipTok); return (int)msg.wParam;
}
