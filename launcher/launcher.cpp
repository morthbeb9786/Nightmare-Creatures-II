// NC2 launcher - picks the folder with your game disc, builds the game for this PC (Install) and starts it (Play).
// Plain Win32 + GDI. The pictures are compiled into the program. Nothing from the game is in here: it only points at a disc image you already own.
//
// Layout it creates (next to the zip you downloaded):
//   NMCII\NMCII Launcher.exe     this program (the desktop shortcut opens it; it also updates the game)
//   NMCII\tools                  the build tools, kept so the launcher can rebuild the game for an update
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
#include <winhttp.h>
#include <commdlg.h>
#include <filesystem>
#include <system_error>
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

static const wchar_t* LAUNCHER_VERSION = L"n6 launcher7";     // shown top left: change it with each launcher patch
static const wchar_t* GAME_VERSION = L"0.7.2";                 // the release number of the game build
static const int SW = 960, SH = 540;          // the window's picture area: the art is made at exactly this size
static const wchar_t* GH_API = L"https://api.github.com/repos/morthbeb9786/Nightmare-Creatures-II/releases/latest";   // the project's own release page (one small request, nothing about you is sent)
static const wchar_t* GH_PAGE = L"https://github.com/morthbeb9786/Nightmare-Creatures-II/releases/latest";
static const wchar_t* GH_ASSET_PREFIX = L"https://github.com/morthbeb9786/Nightmare-Creatures-II/";          // an update is only ever downloaded from here
enum { WM_LOGTEXT = WM_APP + 1, WM_STATUS, WM_FINISHED, WM_UPDCHECK };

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
static bool isFile(const ws& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static bool endsWith(const ws& s, const ws& t) { return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0; }
static ws verOf(const ws& tag) { size_t i = 0; while (i < tag.size() && !iswdigit(tag[i])) i++; size_t j = i; while (j < tag.size() && (iswdigit(tag[j]) || tag[j] == L'.')) j++; return tag.substr(i, j - i); }   // "v0.7.2" -> "0.7.2"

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
    // the installed folder is checked FIRST: since 0.7.2 it keeps a tools folder (for updates), which must not make it look like a setup folder
    if (exists(join(join(g_exeDir, L"bin"), L"nmcii.exe"))) {
        g_game = g_exeDir; g_root = parentOf(g_exeDir); g_tools = join(g_exeDir, L"tools");
    } else if (isDir(join(g_exeDir, L"tools")) && exists(join(join(join(g_exeDir, L"tools"), L"toolchain"), L"bin"))) {      // the unzipped setup folder
        g_setupMode = true; g_setupDir = g_exeDir; g_tools = join(g_exeDir, L"tools");
        ws par = parentOf(g_setupDir);
        // unzipping with "Extract All" makes NMCII-Setup\NMCII-Setup: use the folder the zip is in
        g_root = (lower(nameOf(par)) == lower(nameOf(g_setupDir)) && !parentOf(par).empty()) ? parentOf(par) : par;
        g_game = join(g_root, L"NMCII");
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
// updates (0.7.2)
static bool g_updating = false;          // the worker is applying an update (and rebuilding) instead of doing a first install
static bool g_fromDownload = false, g_pending = false, g_updAvail = false, g_checking = false;
static ws g_updTag, g_updPage, g_updAsset, g_latest, g_dlPath, g_zipPath, g_pendVer, g_newVer, g_relaunch, g_myVer;
static bool updMode();
static ws myVer() { return g_myVer.empty() ? ws(GAME_VERSION) : g_myVer; }

struct Btn { RECT r; const wchar_t* text; };
static Btn B_browse = {{610, 414, 700, 448}, L"Browse..."}, B_install = {{716, 414, 816, 448}, L"Install"}, B_play = {{828, 414, 920, 448}, L"Play"}, B_details = {{836, 486, 920, 506}, L"Details"};
static const Btn* g_hot = nullptr; static const Btn* g_down = nullptr;
static bool updMode() { return !g_setupMode && installed(); }        // the installed folder: the buttons are Update file... / Check updates / Play (or Update)
static bool btnEnabled(const Btn* b) {
    bool busy = g_mode == M_INSTALLING;
    if (b == &B_browse) return !busy && (g_setupMode || installed());
    if (b == &B_install) return !busy && (g_setupMode || (installed() && !g_checking));
    if (b == &B_play) return !busy && installed();
    return true;
}
static const wchar_t* btnText(const Btn& b) {
    if (updMode()) {
        bool up = g_pending || g_updAvail;
        if (&b == &B_play) return up ? L"Update" : L"Play";           // when a newer version exists the big button is UPDATE; when the update has finished it is PLAY again
        if (&b == &B_install) return up ? L"Play anyway" : L"Check updates";
        if (&b == &B_browse) return L"Update file...";
    }
    return b.text;
}
static int g_boxR = 600;                                              // right edge of the folder box (shorter in the installed folder to make room for the wider buttons)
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
    textAt(btnText(b), x, y + (dn ? 1 : 0), w, h, f_btn, en ? RGB(244, 226, 214) : RGB(110, 96, 100), DT_CENTER | DT_SINGLELINE | DT_VCENTER);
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
    textAt(ws(L"game: ") + myVer(), 14, 22, 400, 16, f_small, RGB(176, 146, 138), DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    if (updMode() && (g_pending || g_updAvail)) textAt(ws(L"update ready: ") + (g_pending ? g_pendVer : verOf(g_updTag)), 14, 38, 400, 16, f_small, RGB(255, 190, 120), DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    // title
    textAt(L"NC2", 38, 32, 400, 80, f_title, RGB(120, 20, 22), DT_LEFT | DT_SINGLELINE | DT_VCENTER); textAt(L"NC2", 36, 30, 400, 80, f_title, RGB(238, 214, 196), DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    textAt(L"a native Windows build, made on your PC from your own game disc", 40, 106, 700, 24, f_sub, RGB(206, 168, 150));
    // controls area
    textAt(L"Your game folder  (the folder that holds your disc image, the .gdi file)", 40, 389, 700, 20, f_small, RGB(214, 188, 172));
    shade(40, 414, g_boxR - 40, 34, 170, 8, 4, 12);
    { HPEN pen = CreatePen(PS_SOLID, 1, RGB(110, 46, 50)); HGDIOBJ op = SelectObject(g_mem, pen), ob = SelectObject(g_mem, GetStockObject(NULL_BRUSH)); Rectangle(g_mem, 40, 414, g_boxR, 448); SelectObject(g_mem, op); SelectObject(g_mem, ob); DeleteObject(pen); }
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
    makeDirs(join(g_game, L"logs")); FILE* lf = _wfopen(join(join(g_game, L"logs"), g_updating ? L"update.log" : L"install.log").c_str(), L"wb");
    bool ok = false; ws why;
    auto stage = [&](const ws& s) { PostMessageW(g_wnd, WM_STATUS, 0, (LPARAM) new ws(s)); emit(lf, L"\n== " + s + L"\n"); };
    auto tool = [&](const wchar_t* n) { return join(g_tools, n); };
    const ws recomp = tool(L"nmcii-recomp.exe"), ce = tool(L"ce_extract.exe"), lift = tool(L"lift.exe"), ninja = tool(L"ninja.exe");
    const ws disc = join(join(g_game, L"game"), L"disc"), work = join(g_game, L"work"), mod = join(join(join(join(work, L"ce"), L"modules"), L"NC2_WCE.exe"), L"memory.bin");
    g_work = work; g_cxxDir = join(join(g_tools, L"toolchain"), L"bin"); g_ninjaDir = g_tools;
    do {
        if (g_updating) emit(lf, L"NMCII update to version " + g_newVer + L"\n(the game disc is already unpacked in " + disc + L"; it is not needed again)\nInstalled in: " + g_game + L"\n");
        else emit(lf, L"NC2 install\nDisc image: " + g_gdi + L"\nInstalling to: " + g_game + L"\n");
        removeTree(work); for (const wchar_t* d : {L"game", L"bin", L"save", L"screenshots", L"work"}) makeDirs(join(g_game, d)); makeDirs(disc);
        struct S { const wchar_t* title; ws cmd; ws cwd; int a, b; bool ninja, hooks; };
        std::vector<S> steps = {
            {L"Unpacking your game disc (a few minutes)...", q(recomp) + L" " + q(g_gdi) + L" " + q(disc), g_game, 2, 30, false, false},
            {L"Opening the game image...", q(ce) + L" " + q(join(disc, L"0WINCEOS.BIN")) + L" " + q(join(work, L"ce")), g_game, 30, 36, false, false},
            {L"Translating the game code (a few minutes)...", q(lift) + L" " + q(mod) + L" " + q(join(join(join(join(work, L"ce"), L"modules"), L"NC2_WCE.exe"), L"functions.txt")) + L" 10000 1000 e9000 " + q(join(work, L"gen")) + L" " + q(join(join(work, L"ce"), L"imports.txt")) + L" NC2_WCE.exe", g_game, 36, 50, false, true},
        };
        const size_t off = g_updating ? 1 : 0;       // an update does not unpack the disc again: it starts at "Opening the game image"
        if (g_updating) steps.erase(steps.begin());
        for (size_t i = 0; i < steps.size() && !g_cancel; i++) {
            stage(steps[i].title); Step st = {steps[i].title, steps[i].cmd, steps[i].cwd, steps[i].a, steps[i].b, steps[i].ninja, steps[i].hooks};
            DWORD rc = runStep(st, lf); g_pct = steps[i].b;
            if (rc == 97) { why = L"Stopped."; break; }
            if (rc != 0) { why = L"A step did not finish (code " + std::to_wstring(rc) + L")."; break; }
            if (i + off == 0 && !exists(join(disc, L"0WINCEOS.BIN"))) { why = L"That does not look like the right disc: the game's main file was not found in it."; break; }
            if (i + off == 1 && !exists(mod)) { why = L"The game's program was not found inside the disc image."; break; }
            if (i + off == 2 && !exists(join(join(work, L"gen"), L"table.cpp"))) { why = L"The translator made no output."; break; }
        }
        if (!why.empty() || g_cancel) break;
        if (!g_updating) {
            stage(L"Copying the game's CD sound tracks...");
            if (copyCdAudio(g_gdi, join(join(g_game, L"game"), L"cdaudio"), lf) <= 0) emit(lf, L"No CD audio was copied: the game will look for it in the disc folder instead.\n");      // not fatal
        }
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
        for (const wchar_t* f : {L"README.txt", L"LICENSE", L"NOTICE.md"}) if (!g_updating && !g_setupDir.empty() && exists(join(g_setupDir, f))) CopyFileW(join(g_setupDir, f).c_str(), join(g_game, f).c_str(), FALSE);
        if (isDir(join(g_tools, L"licenses"))) copyTree(join(g_tools, L"licenses"), join(g_game, L"licenses"));
        if (!g_updating) {
            CopyFileW(g_exePath.c_str(), join(g_game, L"NMCII Launcher.exe").c_str(), FALSE);
            WritePrivateProfileStringW(L"launcher", L"GameFolder", g_gdi.c_str(), join(g_game, L"launcher.ini").c_str());
            if (g_setupMode) {      // keep the build tools (compiler, translator, runtime source) so the launcher can rebuild the game for an update without the setup folder
                stage(L"Keeping the build tools so the launcher can update the game later...");
                removeTree(join(g_game, L"tools"));
                if (!copyTree(g_tools, join(g_game, L"tools"))) emit(lf, L"Some build tools could not be kept: the launcher will not be able to update the game by itself (use the full download again then).\n");      // not fatal
            }
        }
        WritePrivateProfileStringW(L"launcher", L"InstalledVersion", g_updating ? g_newVer.c_str() : GAME_VERSION, join(g_game, L"launcher.ini").c_str());
        if (g_updating) DeleteFileW(join(g_game, L"update.txt").c_str());      // update.txt means "new files are in place but not built yet": the build is done
        stage(L"Tidying up..."); removeTree(work);
        if (!g_updating) { wchar_t desk[MAX_PATH] = {}; if (SHGetSpecialFolderPathW(nullptr, desk, CSIDL_DESKTOPDIRECTORY, FALSE) && desk[0]) makeShortcut(join(desk, L"NMCII.lnk"), join(g_game, L"NMCII Launcher.exe"), L"", g_game, L"NMCII"); }      // the shortcut opens the launcher (Play / Update)
        ok = true;
    } while (false);
    if (!ok && why.empty()) why = L"Stopped.";
    emit(lf, ok ? L"\nDone.\n" : L"\nFAILED: " + why + L"\n"); if (lf) fclose(lf);
    CoUninitialize();
    PostMessageW(g_wnd, WM_FINISHED, ok ? 1 : 0, (LPARAM) new ws(why));
    return 0;
}

// ------------------------------------------------------------------ updates (0.7.2)
// The launcher asks the project's GitHub release page which version is the newest (one small request, nothing about you is sent). It never downloads anything by itself:
// the UPDATE button asks first, then fetches NMCII-Update.zip from the project's own release, puts the new files in the tools folder and rebuilds the game, like an install
// but without the disc (the unpacked game is kept in game\disc). A zip that was downloaded some other way can be used with "Update file...".
static bool parseVer(const ws& s, int v[3]) {
    v[0] = v[1] = v[2] = 0; size_t i = 0; while (i < s.size() && !iswdigit(s[i])) i++; if (i >= s.size()) return false;
    for (int k = 0; k < 3; k++) { int n = 0; bool any = false; while (i < s.size() && iswdigit(s[i])) { n = n * 10 + (s[i] - L'0'); i++; any = true; } if (!any) break; v[k] = n; if (i < s.size() && s[i] == L'.') i++; else break; }
    return true;
}
static int cmpVer(const ws& a, const ws& b) { int x[3], y[3]; if (!parseVer(a, x) || !parseVer(b, y)) return 0; for (int k = 0; k < 3; k++) if (x[k] != y[k]) return x[k] < y[k] ? -1 : 1; return 0; }
static bool httpFetch(const ws& url, std::string* body, const ws& saveTo, ws& err) {
    URL_COMPONENTSW uc = {}; uc.dwStructSize = sizeof uc; wchar_t host[256] = {}, path[2048] = {}, extra[2048] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 256; uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048; uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { err = L"the address is not valid"; return false; }
    HINTERNET s = WinHttpOpen(L"NMCII-Launcher", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { err = L"Windows could not start a web request"; return false; }
    WinHttpSetTimeouts(s, 10000, 10000, 20000, 60000);
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0), r = nullptr; bool ok = false; FILE* out = nullptr;
    if (c) { ws full = ws(path) + ws(extra); r = WinHttpOpenRequest(c, L"GET", full.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0); }
    if (!r) err = L"could not reach the server";
    else {
        if (lower(host) == L"api.github.com") WinHttpAddRequestHeaders(r, L"Accept: application/vnd.github+json", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
        if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(r, nullptr)) err = L"no answer (are you online?)";
        else {
            DWORD code = 0, sz = sizeof code; WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
            if (code != 200) err = L"GitHub answered " + std::to_wstring(code) + (code == 404 ? L" (no release is published yet)" : L"");
            else {
                if (!saveTo.empty()) { out = _wfopen(saveTo.c_str(), L"wb"); if (!out) err = L"the file could not be written"; }
                if (saveTo.empty() || out) {
                    ok = true; std::vector<char> buf(65536);
                    for (;;) {
                        DWORD got = 0; if (!WinHttpReadData(r, buf.data(), (DWORD)buf.size(), &got)) { ok = false; err = L"the download stopped"; break; }
                        if (got == 0) break;
                        if (out) { if (fwrite(buf.data(), 1, got, out) != got) { ok = false; err = L"the disk is full or the file cannot be written"; break; } } else body->append(buf.data(), got);
                        if (!out && body->size() > 4 * 1024 * 1024) break;
                    }
                }
            }
        }
    }
    if (out) fclose(out);
    if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c); WinHttpCloseHandle(s);
    return ok;
}
static ws jsonStr(const std::string& j, const char* key, size_t from = 0, size_t* endAt = nullptr) {      // the first "key": "value" at or after from
    std::string k = std::string("\"") + key + "\""; size_t p = j.find(k, from); if (p == std::string::npos) return ws();
    p = j.find(':', p + k.size()); if (p == std::string::npos) return ws(); p++;
    while (p < j.size() && (j[p] == ' ' || j[p] == '\n' || j[p] == '\r' || j[p] == '\t')) p++;
    if (p >= j.size() || j[p] != '"') return ws(); p++;
    std::string v; while (p < j.size() && j[p] != '"') { if (j[p] == '\\' && p + 1 < j.size()) p++; v += j[p]; p++; }
    if (endAt) *endAt = p; return u8w(v);
}
static DWORD WINAPI updCheckThread(LPVOID manual) {
    std::string body; ws err; int result = 0;
    if (httpFetch(GH_API, &body, ws(), err)) {
        ws tag = jsonStr(body, "tag_name"), page = jsonStr(body, "html_url"), asset;
        for (size_t at = 0; at != std::string::npos;) {      // the download link of NMCII-Update.zip among the release's files
            size_t e = 0; ws u = jsonStr(body, "browser_download_url", at, &e); if (u.empty()) break; if (endsWith(u, L"NMCII-Update.zip")) { asset = u; break; } at = e;
        }
        if (tag.empty()) err = L"GitHub's answer could not be read";
        else { g_updTag = tag; g_updPage = page.empty() ? ws(GH_PAGE) : page; g_updAsset = asset; g_latest = verOf(tag); result = cmpVer(g_latest, myVer()) > 0 ? 2 : 1; }
    }
    if (result == 0) { g_latest.clear(); g_updTag = err; }      // the error text travels in g_updTag
    PostMessageW(g_wnd, WM_UPDCHECK, (WPARAM)result, (LPARAM)manual);
    return 0;
}
static void startUpdateCheck(bool manual) {
    if (g_checking) return;
    g_checking = true; if (manual) setStatus(L"Checking GitHub for a newer version...");
    HANDLE t = CreateThread(nullptr, 0, updCheckThread, (LPVOID)(INT_PTR)(manual ? 1 : 0), 0, nullptr); if (t) CloseHandle(t); else g_checking = false;
}
static ws readAllText(const ws& p) {
    FILE* f = _wfopen(p.c_str(), L"rb"); if (!f) return ws(); std::string s; char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0 && s.size() < 65536) s.append(b, n); fclose(f); return u8w(s);
}
static ws kv(const ws& text, const ws& key) {      // "key=value" on a line of update.txt
    size_t p = 0; while (p < text.size()) {
        size_t e = text.find(L'\n', p); if (e == ws::npos) e = text.size(); ws line = text.substr(p, e - p); while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
        if (line.size() > key.size() && line.compare(0, key.size(), key) == 0 && line[key.size()] == L'=') return line.substr(key.size() + 1);
        p = e + 1;
    } return ws();
}
static bool runHidden(const ws& cmd, DWORD ms, DWORD* code) {
    STARTUPINFOW si = {}; si.cb = sizeof si; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE; PROCESS_INFORMATION pi = {}; std::vector<wchar_t> c(cmd.begin(), cmd.end()); c.push_back(0);
    if (!CreateProcessW(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    DWORD w = WaitForSingleObject(pi.hProcess, ms); DWORD ec = 1; if (w == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &ec); else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); if (code) *code = ec; return w == WAIT_OBJECT_0;
}
static bool gameIsRunning() {      // the game program cannot be replaced while it runs
    ws exe = gameExe(); if (!exists(exe)) return false;
    HANDLE h = CreateFileW(exe.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION || GetLastError() == ERROR_ACCESS_DENIED; CloseHandle(h); return false;
}
static ws pendingVersion() {      // update.txt in the game folder means "new files are in place, the rebuild has not finished yet"
    ws t = readAllText(join(g_game, L"update.txt"));
    return kv(t, L"product") == L"NMCII-Update" ? kv(t, L"version") : ws();
}
static void loadMyVer() { wchar_t b[64] = {}; GetPrivateProfileStringW(L"launcher", L"InstalledVersion", L"", b, 64, iniPath().c_str()); g_myVer = (installed() && b[0]) ? ws(b) : ws(); }
static void trimStaleSource() {      // update-files.txt lists the source files of the update: any other .cpp/.h/.inc left over from an older version could break the build
    ws list = readAllText(join(g_game, L"update-files.txt")); if (list.empty()) return;
    ws norm = L"\n"; for (wchar_t c : lower(list)) if (c != L'\r') norm += c; norm += L"\n";
    ws rt = join(join(g_tools, L"source"), L"runtime"); std::error_code ec; std::vector<std::filesystem::path> gone;
    for (auto& e : std::filesystem::directory_iterator(std::filesystem::path(rt), ec)) {
        ws x = lower(e.path().extension().wstring()); if (x != L".cpp" && x != L".h" && x != L".inc") continue;
        if (norm.find(L"\n" + lower(e.path().filename().wstring()) + L"\n") == ws::npos) gone.push_back(e.path());
    }
    for (auto& g : gone) std::filesystem::remove(g, ec);
}
// can this install rebuild itself? (it needs the kept build tools and the unpacked game disc)
static bool updatePrereq(ws& err) {
    if (!installed() || !exists(join(join(join(g_tools, L"toolchain"), L"bin"), L"clang++.exe")) || !exists(join(g_tools, L"ninja.exe")) || !exists(join(join(join(g_game, L"game"), L"disc"), L"0WINCEOS.BIN"))) {
        err = L"This install cannot update itself: the build tools or the unpacked game disc are not here (installs older than 0.7.2 did not keep them). Run the new full NMCII-Setup.zip once: your saves and settings are kept, and after that updates are one button.";
        return false;
    }
    if (gameIsRunning()) { err = L"The game is running. Close it first, then try again."; return false; }
    return true;
}
// Puts the files of an NMCII-Update.zip in place (new runtime source, translator, new launcher). The rebuild is started by the caller. Nothing is removed from the install except the old source files.
static bool applyUpdateZip(const ws& zip, bool fromOurDownload, ws& err) {
    if (!isFile(zip)) { err = L"That file was not found."; return false; }
    ws tmp = join(g_game, L"update-temp"); std::error_code ec; std::filesystem::remove_all(std::filesystem::path(tmp), ec); std::filesystem::create_directories(std::filesystem::path(tmp), ec);
    ws sys = envVar(L"SystemRoot"); if (sys.empty()) sys = L"C:\\Windows";
    ws tar = join(join(sys, L"System32"), L"tar.exe"); DWORD code = 1; bool ran = false;
    if (exists(tar)) ran = runHidden(q(tar) + L" -xf " + q(zip) + L" -C " + q(tmp), 300000, &code);
    if (!ran || code != 0) {
        ws ps = join(join(join(sys, L"System32"), L"WindowsPowerShell\\v1.0"), L"powershell.exe");
        ran = runHidden(q(ps) + L" -NoProfile -Command \"Expand-Archive -LiteralPath '" + zip + L"' -DestinationPath '" + tmp + L"' -Force\"", 300000, &code);
    }
    if (!ran || code != 0) { err = L"The update file could not be unpacked."; std::filesystem::remove_all(std::filesystem::path(tmp), ec); return false; }
    ws root;      // the zip holds NMCII-Update\NMCII\... (a copy of the game folder)
    for (const ws& c : std::initializer_list<ws>{tmp, join(tmp, L"NMCII-Update"), join(join(tmp, L"NMCII-Update"), L"NMCII"), join(tmp, L"NMCII")}) if (exists(join(c, L"update.txt"))) { root = c; break; }
    if (root.empty()) root = tmp;
    ws info = readAllText(join(root, L"update.txt")), ver = kv(info, L"version");
    if (kv(info, L"product") != L"NMCII-Update" || ver.empty()) { err = L"That is not an NMCII update file (update.txt is missing or wrong)."; std::filesystem::remove_all(std::filesystem::path(tmp), ec); return false; }
    if (!exists(join(join(join(root, L"tools"), L"source"), L"runtime"))) { err = L"The update file holds no game source files."; std::filesystem::remove_all(std::filesystem::path(tmp), ec); return false; }
    if (cmpVer(ver, myVer()) < 0) { err = L"That update file is version " + ver + L", older than the version you have (" + myVer() + L")."; std::filesystem::remove_all(std::filesystem::path(tmp), ec); return false; }
    g_newVer = ver;
    // the old source files go first, so a file that a newer version no longer has cannot stay behind and break the build
    ws rt = join(join(g_tools, L"source"), L"runtime");
    for (auto& e : std::filesystem::directory_iterator(std::filesystem::path(rt), ec)) { ws n = lower(e.path().extension().wstring()); if (n == L".cpp" || n == L".h" || n == L".inc") std::filesystem::remove(e.path(), ec); }
    ec.clear();
    std::filesystem::copy(std::filesystem::path(join(root, L"tools")), std::filesystem::path(g_tools), std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) { err = L"The new files could not be copied: " + u8w(ec.message()); return false; }
    for (const wchar_t* f : {L"update.txt", L"update-files.txt", L"README.txt"}) if (isFile(join(root, f))) CopyFileW(join(root, f).c_str(), join(g_game, f).c_str(), FALSE);      // update.txt stays until the rebuild has finished, so a failed rebuild can be retried
    ws nl = join(root, L"NMCII Launcher.exe"), me = join(g_game, L"NMCII Launcher.exe");
    if (isFile(nl)) {
        ws old = me + L".old"; DeleteFileW(old.c_str());
        if (lower(g_exePath) == lower(me)) { if (MoveFileExW(me.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) { if (CopyFileW(nl.c_str(), me.c_str(), FALSE)) g_relaunch = me; else MoveFileExW(old.c_str(), me.c_str(), MOVEFILE_REPLACE_EXISTING); } }
        else if (CopyFileW(nl.c_str(), me.c_str(), FALSE)) g_relaunch = me;
    }
    std::filesystem::remove_all(std::filesystem::path(tmp), ec);
    {   // the downloaded update file (or one that sits in the game's update folder) is not needed any more: remove it, and the folder when it is empty
        ws upd = join(g_game, L"update"), zl = lower(zip), ul = lower(upd) + L"\\";
        if (fromOurDownload || zl.compare(0, ul.size(), ul) == 0) DeleteFileW(zip.c_str());
        RemoveDirectoryW(upd.c_str());
    }
    return true;
}
// the worker of an update: [download] -> put the files in place -> rebuild (the install pipeline without the disc)
static DWORD WINAPI updateThread(LPVOID) {
    ws err;
    auto fail = [&](const ws& why) { PostMessageW(g_wnd, WM_FINISHED, 0, (LPARAM) new ws(why)); return (DWORD)0; };
    if (g_fromDownload) {
        PostMessageW(g_wnd, WM_STATUS, 0, (LPARAM) new ws(L"Downloading NMCII-Update.zip from GitHub. Please keep this window open."));
        std::error_code ec; std::filesystem::create_directories(std::filesystem::path(parentOf(g_dlPath)), ec);
        if (!httpFetch(g_updAsset, nullptr, g_dlPath, err)) { DeleteFileW(g_dlPath.c_str()); return fail(L"The download failed: " + err + L"."); }
        g_pct = 6; g_zipPath = g_dlPath;
    }
    if (!g_zipPath.empty()) {
        PostMessageW(g_wnd, WM_STATUS, 0, (LPARAM) new ws(L"Unpacking the update..."));
        if (!applyUpdateZip(g_zipPath, g_fromDownload, err)) return fail(err);
        g_pct = 10;
    } else { trimStaleSource(); g_newVer = g_pendVer; }      // only the rebuild is left (the files were already in place)
    return installThread(nullptr);      // posts WM_FINISHED itself
}
static void beginUpdateJob(bool download, const ws& zip) {
    g_updating = true; g_fromDownload = download; g_zipPath = zip; g_relaunch.clear();
    SetWindowTextW(g_log, L""); g_cancel = 0; g_pct = 1; g_mode = M_INSTALLING; setStatus(L"Starting the update..."); g_showLog = true; ShowWindow(g_log, SW_SHOW);
    g_thread = CreateThread(nullptr, 0, updateThread, nullptr, 0, nullptr);
    if (!g_thread) { g_mode = M_IDLE; g_updating = false; setStatus(L"The update could not be started.", true); }
}
static const wchar_t* kTimeNote = L"(about ten minutes to half an hour). Your saves and settings are kept. Keep this window open until it says Updated.";
static void onUpdateClicked() {
    if (g_mode == M_INSTALLING) return;
    ws err; if (!updatePrereq(err)) { setStatus(err, true); return; }
    if (g_pending) {      // the new files are already in place: only the rebuild is left
        ws m = L"The new files for version " + g_pendVer + L" are in place.\n\nUPDATE now rebuilds the game on your PC with them " + kTimeNote;
        if (MessageBoxW(g_wnd, m.c_str(), L"Update", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return;
        beginUpdateJob(false, ws()); return;
    }
    if (g_updAsset.empty() || g_updAsset.compare(0, wcslen(GH_ASSET_PREFIX), GH_ASSET_PREFIX) != 0) {
        ShellExecuteW(nullptr, L"open", g_updPage.empty() ? GH_PAGE : g_updPage.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        setStatus(L"This release has no NMCII-Update.zip. The download page was opened: get the full NMCII-Setup.zip there."); return;
    }
    ws msg = L"Version " + verOf(g_updTag) + L" is ready.\n\nUPDATE downloads NMCII-Update.zip (a small file) from the project's GitHub release page:\n" + g_updAsset +
             L"\n\nThen it puts the new files in place and rebuilds the game on your PC " + kTimeNote + L" Close the game first.\n\nPress OK to download and update, or Cancel.";
    if (MessageBoxW(g_wnd, msg.c_str(), L"Update", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return;
    g_dlPath = join(join(g_game, L"update"), L"NMCII-Update.zip"); beginUpdateJob(true, ws());
}
static void pickUpdateFile() {      // "Update file...": an NMCII-Update.zip that was downloaded by hand
    ws err; if (!updatePrereq(err)) { setStatus(err, true); return; }
    wchar_t f[MAX_PATH * 2] = {}; OPENFILENAMEW o = {}; o.lStructSize = sizeof o; o.hwndOwner = g_wnd; o.lpstrFilter = L"NMCII update file (*.zip)\0*.zip\0All files\0*.*\0"; o.lpstrFile = f; o.nMaxFile = MAX_PATH * 2;
    o.lpstrTitle = L"Choose NMCII-Update.zip"; o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&o)) return;
    ws m = L"Use this update file?\n\n" + ws(f) + L"\n\nIt puts the new files in place and rebuilds the game on your PC " + kTimeNote + L" Close the game first.";
    if (MessageBoxW(g_wnd, m.c_str(), L"Update", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return;
    beginUpdateJob(false, f);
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
    if (g_updating) {      // an update: on success the big button is PLAY again; on a failure the files may be in place already (then UPDATE only rebuilds)
        g_updating = false;
        if (!ok) { g_pendVer = pendingVersion(); g_pending = !g_pendVer.empty(); g_pct = 0; setStatus(why.empty() ? L"The update stopped." : why, true); if (why != L"Stopped.") { g_showLog = true; ShowWindow(g_log, SW_SHOW); } return; }
        loadMyVer(); g_pending = false; g_pendVer.clear(); g_updAvail = cmpVer(g_latest, myVer()) > 0; g_pct = 100; setStatus(L"Updated to version " + myVer() + L". Press Play.");
        tick();
        if (!g_relaunch.empty()) {      // the launcher itself was replaced: open the new one (it shows Play) and close this one
            MessageBoxW(g_wnd, (L"Updated to version " + myVer() + L".\n\nThe launcher will now open again with the new version.").c_str(), L"NC2 launcher", MB_OK | MB_ICONINFORMATION);
            ShellExecuteW(nullptr, L"open", g_relaunch.c_str(), nullptr, g_game.c_str(), SW_SHOWNORMAL); DestroyWindow(g_wnd);
        }
        return;
    }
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
    if (updMode()) {      // the installed folder: Update file... / Check updates (Play anyway) / Play (Update)
        if (b == &B_browse) pickUpdateFile();
        else if (b == &B_install) { if (g_pending || g_updAvail) { if (playGame()) DestroyWindow(g_wnd); else setStatus(L"The game could not be started. See logs\\run.log.", true); } else startUpdateCheck(true); }
        else if (b == &B_play) { if (g_pending || g_updAvail) onUpdateClicked(); else if (playGame()) DestroyWindow(g_wnd); else setStatus(L"The game could not be started. See logs\\run.log.", true); }
        else if (b == &B_details) { g_showLog = !g_showLog; ShowWindow(g_log, g_showLog ? SW_SHOW : SW_HIDE); }
        return;
    }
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
    case WM_UPDCHECK: {
        g_checking = false; int res = (int)w; bool manual = l != 0;
        if (res == 0) { if (manual) setStatus(L"Could not check for updates: " + g_updTag + L".", true); else if (!g_pending) setStatus(L"Installed. Press Play."); }
        else if (res == 1) { g_updAvail = false; if (manual || !g_pending) setStatus(manual ? L"You have the newest version (" + myVer() + L")." : L"Installed. Press Play."); }
        else { g_updAvail = true; setStatus(L"Version " + verOf(g_updTag) + L" is available. Press Update (or Play anyway)."); }
        return 0; }
    case WM_FINISHED: { ws* s = (ws*)l; ws why = *s; delete s; onFinished(w != 0, why); return 0; }
    case WM_CLOSE:
        if (g_mode == M_INSTALLING) { if (MessageBoxW(h, g_updating ? L"The update is still running. Stop it and close?" : L"The install is still running. Stop it and close?", L"NC2 launcher", MB_YESNO | MB_ICONQUESTION) != IDYES) return 0; g_cancel = 1; if (g_child) TerminateProcess(g_child, 1); if (g_thread) WaitForSingleObject(g_thread, 5000); }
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
    loadMyVer();
    if (updMode()) {      // the installed folder: wider buttons, the update check
        B_browse.r = {494, 414, 614, 448}; B_install.r = {624, 414, 744, 448}; B_play.r = {756, 414, 920, 448}; g_boxR = 480; MoveWindow(g_edit, 46, 421, 428, 20, TRUE);
        DeleteFileW((g_exePath + L".old").c_str());      // the launcher that an update replaced
        g_pendVer = pendingVersion(); g_pending = !g_pendVer.empty();
    }
    if (installed()) { setStatus(L"Installed. Press Play."); SetWindowTextW(g_edit, saved.c_str()); if (!g_setupMode) EnableWindow(g_edit, FALSE); else setStatus(L"NC2 is already installed next to this download. Press Play, or Install to reinstall (your saves are kept)."); }
    else if (!g_setupMode) { setStatus(L"This folder has no installed game. Run the launcher from the setup folder to install.", true); EnableWindow(g_edit, FALSE); }
    else if (!saved.empty()) { SetWindowTextW(g_edit, saved.c_str()); ws g = findGdi(saved); if (!g.empty()) setStatus(L"Found: " + nameOf(g) + L"  -  press Install."); }
    if (updMode()) { if (g_pending) setStatus(L"The new files for version " + g_pendVer + L" are in place but the game was not rebuilt yet. Press Update to finish."); else { setStatus(L"Installed. Checking for updates..."); startUpdateCheck(false); } }
    ShowWindow(g_wnd, show); UpdateWindow(g_wnd); tick();
    MSG msg; while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    Gdiplus::GdiplusShutdown(g_gdipTok); return (int)msg.wParam;
}
