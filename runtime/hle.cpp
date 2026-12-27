// hle.cpp: host replacements for the operating system functions the program imports.
// Written from the public Win32 / C runtime behaviour. Nothing from any game or from Microsoft code.
#include <atomic>
#include "host.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <ctime>
#include <chrono>
#include <thread>
#include <string>
#include <unordered_map>

static double dr(Cpu& c, int reg) { return get_dr(c, reg); }
static void ret_double(Cpu& c, double v) { if (mathlog_on()) { g_mathlog_n++; fprintf(stderr, "[math] pr=%08x args dr4=%g dr6=%g -> %g\n", c.pr, get_dr(c, 4), get_dr(c, 6), v); } set_dr(c, 0, v); uint64_t u; memcpy(&u, &v, 8); c.r[0] = (uint32_t)u; c.r[1] = (uint32_t)(u >> 32); }

static void os_dbgstr(Cpu& c) { fprintf(stderr, "[game] %s", wide_to_utf8(gwstr(ARG(0))).c_str()); }

// ---- C runtime: memory and strings ---------------------------------------------------------------
// debug watch (watch.txt) for bulk writes: memcpy/memset into the watched range are logged when they change it
static void watch_bulk(Cpu& c, const char* what, uint32_t d, uint32_t src, uint32_t n, void (*op)(uint32_t, uint32_t, uint32_t)) {
    bool hit = g_wlen && n && d < g_wlo + g_wlen && d + n > g_wlo;
    uint8_t before[1024]; uint32_t len = g_wlen > 1024 ? 1024 : g_wlen;
    if (hit) memcpy(before, G + g_wlo, len);
    op(d, src, n);
    if (!hit || memcmp(before, G + g_wlo, len) == 0) return;
    static int cnt = 0; if (cnt++ >= 20000) return;
    fprintf(stderr, "[watch] %s dst=%08x src=%08x n=%u, changed:", what, d, src, n);
    for (uint32_t i = 0; i + 4 <= len; i += 4) { uint32_t a, b; memcpy(&a, before + i, 4); memcpy(&b, G + g_wlo + i, 4); if (a != b) { float f; memcpy(&f, &b, 4); fprintf(stderr, " %08x=%g", g_wlo + i, f); } }
    fprintf(stderr, "  calls (newest first):"); for (int i = 0; i < 8; i++) fprintf(stderr, " %x", t_ring[(t_ringn - 1 - i) & 255]); fprintf(stderr, "  pr=%x\n", c.pr);
}
static void do_memmove(uint32_t d, uint32_t s, uint32_t n) { memmove(G + d, G + s, n); }
static void do_memset(uint32_t d, uint32_t v, uint32_t n) { memset(G + d, (int)v, n); }
static void os_memcpy(Cpu& c) { watch_bulk(c, "memcpy", ARG(0), ARG(1), ARG(2), do_memmove); RET(ARG(0)); }
static void os_memset(Cpu& c) { watch_bulk(c, "memset", ARG(0), ARG(1), ARG(2), do_memset); RET(ARG(0)); }
static void os_memcmp(Cpu& c) { RET(memcmp(G + ARG(0), G + ARG(1), ARG(2))); }
static void os_strlen(Cpu& c) { RET(strlen(gstr(ARG(0)))); }
static void os_strcpy(Cpu& c) { strcpy(gstr(ARG(0)), gstr(ARG(1))); RET(ARG(0)); }
static void os_strncpy(Cpu& c) { strncpy(gstr(ARG(0)), gstr(ARG(1)), ARG(2)); RET(ARG(0)); }
static void os_strcat(Cpu& c) { strcat(gstr(ARG(0)), gstr(ARG(1))); RET(ARG(0)); }
static void os_strcmp(Cpu& c) { RET(strcmp(gstr(ARG(0)), gstr(ARG(1)))); }
static void os_strncmp(Cpu& c) { RET(strncmp(gstr(ARG(0)), gstr(ARG(1)), ARG(2))); }
static void os_strstr(Cpu& c) { char* p = strstr(gstr(ARG(0)), gstr(ARG(1))); RET(p ? (uint32_t)(p - (char*)G) : 0); }
static void os_wcscmp(Cpu& c) {
    const uint16_t* a = gwstr(ARG(0)); const uint16_t* b = gwstr(ARG(1));
    while (*a && *a == *b) { a++; b++; }
    RET((int)*a - (int)*b);
}
static void os_toupper(Cpu& c) { int v = (int)ARG(0); RET((v >= 'a' && v <= 'z') ? v - 32 : v); }
static void os_abs(Cpu& c) { int v = (int)ARG(0); RET(v < 0 ? -v : v); }
static void os_atoi(Cpu& c) { RET(atoi(gstr(ARG(0)))); }
static void os_atol(Cpu& c) { RET(atol(gstr(ARG(0)))); }
static uint32_t g_rand = 1;
static void os_rand(Cpu& c) { g_rand = g_rand * 214013u + 2531011u; RET((g_rand >> 16) & 0x7fff); }

// ---- heap ----------------------------------------------------------------------------------------------
static void os_malloc(Cpu& c) { RET(gmalloc(ARG(0))); }
static void os_free(Cpu& c) { gfree(ARG(0)); }
static void os_realloc(Cpu& c) { RET(grealloc(ARG(0), ARG(1))); }
static void os_LocalAlloc(Cpu& c) { uint32_t a = gmalloc(ARG(1)); if (a && (ARG(0) & 0x40)) memset(G + a, 0, ARG(1)); RET(a); }  // LMEM_ZEROINIT
static void os_LocalFree(Cpu& c) { gfree(ARG(0)); RET(0); }
static void os_LocalSize(Cpu& c) { RET(gsize(ARG(0))); }
static void os_LocalReAlloc(Cpu& c) { RET(grealloc(ARG(0), ARG(1))); }
static void os_HeapCreate(Cpu& c) { RET(0x7e570001); }
static void os_HeapDestroy(Cpu& c) { RET(1); }
static void os_HeapValidate(Cpu& c) { RET(1); }
static void os_HeapAlloc(Cpu& c) { uint32_t a = gmalloc(ARG(2)); if (a && (ARG(1) & 8)) memset(G + a, 0, ARG(2)); RET(a); }  // HEAP_ZERO_MEMORY
static void os_HeapFree(Cpu& c) { gfree(ARG(2)); RET(1); }
static void os_HeapReAlloc(Cpu& c) { RET(grealloc(ARG(2), ARG(3))); }

// ---- time ---------------------------------------------------------------------------------------------
static std::chrono::steady_clock::time_point g_t0 = std::chrono::steady_clock::now();
static std::atomic<uint64_t> g_paused_us{0};     // time spent in the pause menu: the game's clock does not count it
static uint64_t now_us() { return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - g_t0).count() - g_paused_us.load(); }
void game_clock_shift(uint64_t us) { g_paused_us += us; }
// "logic clock": with logic_hz set in display.cfg (e.g. fps_limit=60, logic_hz=30) the game's clock only moves on every Nth frame,
// so the game keeps flipping at 60 per second (what its sound code expects) but its movement steps in 30 Hz jumps (what its physics was made for)
static std::atomic<uint64_t> g_game_clock_us{0}; static std::atomic<bool> g_clock_on{false};
void game_clock_flip(uint64_t flips, int every) {
    if (every <= 1) return;
    static uint64_t base = 0;   // game clock at the last "real" frame
    uint64_t k = flips % (uint64_t)every;
    if (k == 0 || !g_clock_on) { uint64_t t = now_us(); if (t < base + 1000) t = base + 1000; base = t; g_game_clock_us = t; g_clock_on = true; }
    else g_game_clock_us = base + 1000 * k;   // in-between frames: the clock moves by only 1 ms, so the game never sees "no time passed" (it may treat 0 as "use a default step")
}
static uint64_t game_us() { return g_clock_on ? g_game_clock_us.load() : now_us(); }
static void os_GetTickCount(Cpu& c) { RET(game_us() / 1000); }
static void os_QueryPerformanceFrequency(Cpu& c) { wr32(ARG(0), 1000000); wr32(ARG(0) + 4, 0); RET(1); }
static void os_QueryPerformanceCounter(Cpu& c) { uint64_t t = game_us(); wr32(ARG(0), (uint32_t)t); wr32(ARG(0) + 4, (uint32_t)(t >> 32)); RET(1); }

// ---- synchronisation (single threaded for now) ------------------------------------------------------------
static void os_nop(Cpu& c) { (void)c; }
static void os_ret1(Cpu& c) { RET(1); }
static void os_ret0(Cpu& c) { RET(0); }

// ---- math: doubles are passed in the register pairs DR4 and DR6, and returned in DR0 ----------------------
static void m_sqrt(Cpu& c) { ret_double(c, sqrt(dr(c, 4))); }
static void m_log(Cpu& c) { ret_double(c, log(dr(c, 4))); }
static void m_fabs(Cpu& c) { ret_double(c, fabs(dr(c, 4))); }
static void m_atan(Cpu& c) { ret_double(c, atan(dr(c, 4))); }
static void m_acos(Cpu& c) { ret_double(c, acos(dr(c, 4))); }
static void m_asin(Cpu& c) { ret_double(c, asin(dr(c, 4))); }
static void m_atan2(Cpu& c) { ret_double(c, atan2(dr(c, 4), dr(c, 6))); }
static void m_pow(Cpu& c) { ret_double(c, pow(dr(c, 4), dr(c, 6))); }
static void m_fmod(Cpu& c) { ret_double(c, fmod(dr(c, 4), dr(c, 6))); }

// ---- resources: the program's own resource directory ---------------------------------------------------------
static const uint32_t RES_ROOT = GUEST_IMAGE_BASE + 0x376000;
static bool res_name_eq(uint32_t dir_off_name, uint32_t want) {
    // want is either an integer id (< 0x10000) or a guest pointer to a wide string
    uint32_t base = RES_ROOT;
    const uint16_t* n = (const uint16_t*)(G + base + (dir_off_name & 0x7fffffff));
    uint16_t len = n[0]; const uint16_t* s = gwstr(want);
    for (int i = 0; i < len; i++) {
        uint16_t a = n[1 + i], b = s[i];
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (a != b) return false;
    }
    return s[len] == 0;
}
static uint32_t res_find_entry(uint32_t dir, uint32_t want) {
    uint32_t d = RES_ROOT + dir;
    uint16_t nn = rd16(d + 12), ni = rd16(d + 14);
    for (int i = 0; i < nn + ni; i++) {
        uint32_t e = d + 16 + 8 * i, nm = rd32(e), off = rd32(e + 4);
        bool match = (nm & 0x80000000) ? (want >= 0x10000 && res_name_eq(nm, want)) : (want < 0x10000 && nm == want);
        if (match) return off;
    }
    return 0xffffffffu;
}
static void os_FindResourceW(Cpu& c) {
    uint32_t name = ARG(1), type = ARG(2);
    uint32_t t = res_find_entry(0, type);
    if (t == 0xffffffffu || !(t & 0x80000000)) { RET(0); return; }
    uint32_t n = res_find_entry(t & 0x7fffffff, name);
    if (n == 0xffffffffu || !(n & 0x80000000)) { RET(0); return; }
    uint32_t d = RES_ROOT + (n & 0x7fffffff);          // language level: take the first entry
    uint32_t e = d + 16, off = rd32(e + 4);
    RET(RES_ROOT + (off & 0x7fffffff));                 // address of the data entry
}
static void os_LoadResource(Cpu& c) { RET(GUEST_IMAGE_BASE + rd32(ARG(1))); }   // data entries hold an offset from the module base

// ---- compiler runtime helpers: software double precision and integer division ---------------------------------------
static void h_muld(Cpu& c) { ret_double(c, dr(c, 4) * dr(c, 6)); }
static void h_addd(Cpu& c) { ret_double(c, dr(c, 4) + dr(c, 6)); }
static void h_subd(Cpu& c) { ret_double(c, dr(c, 4) - dr(c, 6)); }
static void h_divd(Cpu& c) { ret_double(c, dr(c, 4) / dr(c, 6)); }
static void h_negd(Cpu& c) { ret_double(c, -dr(c, 4)); }
// single precision helpers: float in fr4, result in fr0 (and r0 as raw bits)
static void ret_float(Cpu& c, float v) { c.fr[0] = v; uint32_t u; memcpy(&u, &v, 4); c.r[0] = u; }
static void h_itos(Cpu& c) { ret_float(c, (float)(int32_t)ARG(0)); }
static void h_utos(Cpu& c) { ret_float(c, (float)ARG(0)); }
static void h_stoi(Cpu& c) { RET((int32_t)c.fr[4]); }
static void h_stou(Cpu& c) { RET((uint32_t)c.fr[4]); }
static void h_itod(Cpu& c) { ret_double(c, (double)(int32_t)ARG(0)); }
static void h_dtoi(Cpu& c) { RET(op_ftrc(dr(c, 4))); }
static void h_gtd(Cpu& c) { RET(dr(c, 4) > dr(c, 6) ? 1 : 0); }
static void h_ltd(Cpu& c) { RET(dr(c, 4) < dr(c, 6) ? 1 : 0); }
static void zdiv(Cpu& c, const char* n) { static int k = 0; if (k++ < 20) fprintf(stderr, "[math] %s by zero, dividend %08x, called from %08x\n", n, ARG(0), c.pr); }
static void h_divls(Cpu& c) { if (!ARG(1)) zdiv(c, "divls"); int32_t b = (int32_t)ARG(1); RET(b ? (int32_t)ARG(0) / b : 0); }
static void h_divlu(Cpu& c) { if (!ARG(1)) zdiv(c, "divlu"); uint32_t b = ARG(1); RET(b ? ARG(0) / b : 0); }
static void h_modls(Cpu& c) { int32_t b = (int32_t)ARG(1); RET(b ? (int32_t)ARG(0) % b : 0); }
static void h_modlu(Cpu& c) { uint32_t b = ARG(1); RET(b ? ARG(0) % b : 0); }

// ---- windows (virtual for now: no host window yet) ----------------------------------------------------
struct WinClass { uint32_t proc; };
struct WinObj { uint32_t proc; uint32_t cls; };
static std::unordered_map<std::string, WinClass> g_classes;
static std::unordered_map<uint32_t, WinObj> g_windows;
static uint32_t g_next_hwnd = 0x1000;
static uint32_t g_quit = 0;

// call a guest function from the host side with up to four arguments, leaving the caller's registers alone
uint32_t guest_call(Cpu& c, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5) {
    Cpu n = c;
    n.r[15] -= 32; wr32(n.r[15] + 16, a4); wr32(n.r[15] + 20, a5);   // fifth and sixth arguments, above the 16 byte register area
    n.r[4] = a0; n.r[5] = a1; n.r[6] = a2; n.r[7] = a3; n.pr = 0;
    call_guest(n, fn);
    return n.r[0];
}
static std::string cname(uint32_t p) { return p < 0x10000 ? "#" + std::to_string(p) : wide_to_utf8(gwstr(p)); }
static void os_RegisterClassW(Cpu& c) {
    uint32_t wc = ARG(0);
    g_classes[cname(rd32(wc + 36))] = WinClass{ rd32(wc + 4) };
    RET(1);
}
static void os_UnregisterClassW(Cpu& c) { g_classes.erase(cname(ARG(0))); RET(1); }
static void os_CreateWindowExW(Cpu& c) {
    uint32_t sp = c.r[15];
    std::string cls = cname(ARG(1));
    auto it = g_classes.find(cls);
    uint32_t proc = it == g_classes.end() ? 0 : it->second.proc;
    uint32_t h = g_next_hwnd; g_next_hwnd += 4;
    g_windows[h] = WinObj{ proc, 0 };
    fprintf(stderr, "[win] CreateWindowExW class=%s title=%s style=%08x pos=%d,%d size=%dx%d -> hwnd %x\n", cls.c_str(), ARG(2) ? wide_to_utf8(gwstr(ARG(2))).c_str() : "", ARG(3),
            (int)rd32(sp + 16), (int)rd32(sp + 20), (int)rd32(sp + 24), (int)rd32(sp + 28), h);
    if (proc) {
        uint32_t cs = gmalloc(48); memset(G + cs, 0, 48);
        wr32(cs, rd32(sp + 44)); wr32(cs + 4, rd32(sp + 40)); wr32(cs + 8, rd32(sp + 36)); wr32(cs + 12, rd32(sp + 32));
        guest_call(c, proc, h, 1 /* WM_CREATE */, 0, cs);
        gfree(cs);
        // the window is shown and in front: tell the game, many titles only read their pad while they think they are active
        guest_call(c, proc, h, 0x18 /* WM_SHOWWINDOW */, 1, 0);
        guest_call(c, proc, h, 0x1C /* WM_ACTIVATEAPP */, 1, 0);
        guest_call(c, proc, h, 6 /* WM_ACTIVATE */, 1, 0);
        guest_call(c, proc, h, 7 /* WM_SETFOCUS */, 0, 0);
    }
    RET(h);
}
static void os_DestroyWindow(Cpu& c) { g_windows.erase(ARG(0)); RET(1); }
static void os_DefWindowProcW(Cpu& c) { RET(0); }
static void os_PostQuitMessage(Cpu& c) { g_quit = 1; }
static void os_GetMessageW(Cpu& c) { RET(g_quit ? 0 : 1); }
static void os_PeekMessageW(Cpu& c) { RET(0); }
static void os_GetForegroundWindow(Cpu& c) { RET(g_windows.empty() ? 0 : g_windows.begin()->first); }
static void os_ClientToScreen(Cpu& c) { RET(1); }
static void os_CallNextHookEx(Cpu& c) { RET(0); }

// ---- firmware (platform utility): the game asks which country, language and sound mode the console is set to ---------------
static void fw_country(Cpu& c) { RET(1); }     // 1 = the Americas
static void fw_language(Cpu& c) { RET(1); }    // 1 = English
static void fw_sound(Cpu& c) { RET(1); }       // 1 = stereo
static void fw_nop(Cpu& c) { RET(1); }

// ---- text conversion (the game's text is plain ASCII / Latin 1) ------------------------------------------------------
static void os_MultiByteToWideChar(Cpu& c) {
    uint32_t src = ARG(2), len = ARG(3), dst = STACKARG(0), dlen = STACKARG(1);
    if ((int32_t)len < 0) len = (uint32_t)strlen(gstr(src)) + 1;
    if (dlen == 0) { RET(len); return; }
    uint32_t n = len < dlen ? len : dlen;
    for (uint32_t i = 0; i < n; i++) wr16(dst + 2 * i, (uint8_t)G[src + i]);
    RET(n);
}
static void os_WideCharToMultiByte(Cpu& c) {
    uint32_t src = ARG(2), len = ARG(3), dst = STACKARG(0), dlen = STACKARG(1);
    if ((int32_t)len < 0) { len = 0; while (rd16(src + 2 * len)) len++; len++; }
    if (dlen == 0) { RET(len); return; }
    uint32_t n = len < dlen ? len : dlen;
    for (uint32_t i = 0; i < n; i++) { uint16_t w = rd16(src + 2 * i); G[dst + i] = w < 256 ? (uint8_t)w : '?'; }
    RET(n);
}

void os_init();
void hle_init_all() {
    struct { const char* n; HleFn f; } t[] = {
        {"memcpy", os_memcpy}, {"memset", os_memset}, {"memcmp", os_memcmp}, {"strlen", os_strlen}, {"strcpy", os_strcpy},
        {"strncpy", os_strncpy}, {"strcat", os_strcat}, {"strcmp", os_strcmp}, {"strncmp", os_strncmp}, {"strstr", os_strstr},
        {"wcscmp", os_wcscmp}, {"toupper", os_toupper}, {"abs", os_abs}, {"atoi", os_atoi}, {"atol", os_atol}, {"rand", os_rand},
        {"malloc", os_malloc}, {"free", os_free}, {"realloc", os_realloc}, {"??2@YAPAXI@Z", os_malloc}, {"??3@YAXPAX@Z", os_free},
        {"LocalAlloc", os_LocalAlloc}, {"LocalFree", os_LocalFree}, {"LocalSize", os_LocalSize}, {"LocalReAlloc", os_LocalReAlloc},
        {"HeapCreate", os_HeapCreate}, {"HeapDestroy", os_HeapDestroy}, {"HeapValidate", os_HeapValidate}, {"HeapAlloc", os_HeapAlloc},
        {"HeapFree", os_HeapFree}, {"HeapReAlloc", os_HeapReAlloc},
        {"GetTickCount", os_GetTickCount}, {"QueryPerformanceFrequency", os_QueryPerformanceFrequency},
        {"QueryPerformanceCounter", os_QueryPerformanceCounter},
        
        {"platutil.dll!FirmwareGetCountryCode", fw_country}, {"platutil.dll!FirmwareGetLanguageCode", fw_language}, {"platutil.dll!FirmwareGetSoundMode", fw_sound}, {"platutil.dll!SetFirmwareValues", fw_nop},
        {"MultiByteToWideChar", os_MultiByteToWideChar}, {"WideCharToMultiByte", os_WideCharToMultiByte},
        {"RegisterClassW", os_RegisterClassW}, {"UnregisterClassW", os_UnregisterClassW}, {"CreateWindowExW", os_CreateWindowExW},
        {"DestroyWindow", os_DestroyWindow}, {"DefWindowProcW", os_DefWindowProcW}, {"PostQuitMessage", os_PostQuitMessage},
        {"GetMessageW", os_GetMessageW}, {"PeekMessageW", os_PeekMessageW}, {"TranslateMessage", os_ret0}, {"DispatchMessageW", os_ret0},
        {"GetForegroundWindow", os_GetForegroundWindow}, {"ClientToScreen", os_ClientToScreen}, {"CallNextHookEx", os_CallNextHookEx},
        {"FindResourceW", os_FindResourceW}, {"LoadResource", os_LoadResource}, {"GetLastError", os_ret0}, {"OutputDebugStringW", os_dbgstr},
        {"_muld", h_muld}, {"_addd", h_addd}, {"_subd", h_subd}, {"_divd", h_divd}, {"_negd", h_negd}, {"_itod", h_itod}, {"_itos", h_itos}, {"_utos", h_utos}, {"_stoi", h_stoi}, {"_stou", h_stou}, {"_dtoi", h_dtoi},
        {"_gtd", h_gtd}, {"_ltd", h_ltd}, {"_divls", h_divls}, {"_divlu", h_divlu}, {"_modls", h_modls}, {"_modlu", h_modlu},
        {"sqrt", m_sqrt}, {"log", m_log}, {"fabs", m_fabs}, {"atan", m_atan}, {"acos", m_acos}, {"asin", m_asin},
        {"atan2", m_atan2}, {"pow", m_pow}, {"fmod", m_fmod},
    };
    for (auto& e : t) hle_register(e.n, e.f);
    os_init();
    (void)os_ret1;
}
