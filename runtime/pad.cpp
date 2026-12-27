// pad.cpp: keyboard and game controller input for the translated game. Controllers (Xbox, PlayStation 4/5, Switch Pro and
// anything else SDL2 knows) are read through SDL2.dll, loaded at run time: if the DLL is missing the game simply runs with the keyboard.
// This file is our own code and contains nothing from any game.
#include "pad.h"
#include <cstdint>
extern uint64_t g_flips;
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <chrono>
#ifdef _WIN32
#include <windows.h>
#endif

// Logical buttons of the game (the Dreamcast pad bit order, directions as the game uses them in menus and in play):
//   0 C, 1 B, 2 A, 3 Start, 4 / 5 = left / right (menu items, turn), 6 / 7 = up / down (menu, walk forward / back), 8 Z, 9 Y, 10 X, 11 D, 16 L, 17 R
struct PadCfg {
    int dir_left = 4, dir_right = 5, dir_up = 6, dir_down = 7;           // which logical button each direction drives
    int a = 2, b = 1, x = 10, y = 9, back = 8, start = 3, lstick = -1, rstick = 11, lb = 16, rb = 17, lt = 16, rt = 17, stick_flip_y = 1;   // controller buttons (by position: a = bottom face button)
    int deadzone = 16000;
};
static PadCfg g_cfg;
static std::atomic<uint32_t> g_pad{0};
static std::atomic<uint32_t> g_menu_state{0}, g_menu_latch{0};   // controller buttons for the in-game menu (bit 0 View/Back, 1 A, 2 B, 3 Start, 4 up, 5 down, 6 left, 7 right); latch = pressed since last read
static std::once_flag g_once;

static void load_cfg() {
    const char* p = getenv("NMCII_INPUTCFG"); FILE* f = fopen(p ? p : "input.cfg", "r");
    if (!f) { fprintf(stderr, "[pad] no input.cfg, using defaults\n"); return; }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == ';') continue;
        char* eq = strchr(line, '='); if (!eq) continue; *eq = 0;
        std::string k = line; while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        int v = atoi(eq + 1);
        struct { const char* n; int* p; } t[] = { {"dir_left", &g_cfg.dir_left}, {"dir_right", &g_cfg.dir_right}, {"dir_up", &g_cfg.dir_up}, {"dir_down", &g_cfg.dir_down},
            {"a", &g_cfg.a}, {"b", &g_cfg.b}, {"x", &g_cfg.x}, {"y", &g_cfg.y}, {"back", &g_cfg.back}, {"start", &g_cfg.start}, {"lstick", &g_cfg.lstick}, {"rstick", &g_cfg.rstick},
            {"lb", &g_cfg.lb}, {"rb", &g_cfg.rb}, {"lt", &g_cfg.lt}, {"rt", &g_cfg.rt}, {"deadzone", &g_cfg.deadzone}, {"stick_flip_y", &g_cfg.stick_flip_y} };
        for (auto& e : t) if (k == e.n) *e.p = v;
    }
    fclose(f);
    fprintf(stderr, "[pad] input.cfg loaded: left=%d right=%d up=%d down=%d\n", g_cfg.dir_left, g_cfg.dir_right, g_cfg.dir_up, g_cfg.dir_down);
}

#ifdef _WIN32
struct Sdl {
    int (*Init)(uint32_t); int (*SetHint)(const char*, const char*); int (*NumJoysticks)(); int (*IsGameController)(int);
    void* (*Open)(int); void (*Close)(void*); int (*Attached)(void*); uint8_t (*Button)(void*, int); int16_t (*Axis)(void*, int); void (*Update)();
    const char* (*Name)(void*); void (*Pump)(); void* (*GetJoystick)(void*); int32_t (*InstanceId)(void*); int32_t (*DeviceInstanceId)(int); const char* (*JoyName)(int); const char* (*Err)();
};
static void pad_thread() {
    HMODULE h = LoadLibraryA("SDL2.dll");
    if (!h) { fprintf(stderr, "[pad] SDL2.dll not found next to the exe: keyboard only\n"); return; }
    Sdl s;
#define L(m, n) *(void**)&s.m = (void*)GetProcAddress(h, n); if (!s.m) { fprintf(stderr, "[pad] SDL2.dll lacks %s: keyboard only\n", n); return; }
    L(Init, "SDL_Init") L(SetHint, "SDL_SetHint") L(NumJoysticks, "SDL_NumJoysticks") L(IsGameController, "SDL_IsGameController") L(Open, "SDL_GameControllerOpen")
    L(Close, "SDL_GameControllerClose") L(Attached, "SDL_GameControllerGetAttached") L(Button, "SDL_GameControllerGetButton") L(Axis, "SDL_GameControllerGetAxis")
    L(Update, "SDL_GameControllerUpdate") L(Name, "SDL_GameControllerName") L(Pump, "SDL_PumpEvents") L(GetJoystick, "SDL_GameControllerGetJoystick")
    L(JoyName, "SDL_JoystickNameForIndex") L(Err, "SDL_GetError") L(InstanceId, "SDL_JoystickInstanceID") L(DeviceInstanceId, "SDL_JoystickGetDeviceInstanceID")
#undef L
    s.SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
    s.SetHint("SDL_JOYSTICK_WGI", "0");          // the Windows.Gaming.Input backend only delivers input to the focused window of this thread, so use XInput
    s.SetHint("SDL_JOYSTICK_RAWINPUT", "0");
    if (s.Init(0x200 | 0x2000) != 0) { fprintf(stderr, "[pad] SDL_Init failed: keyboard only\n"); return; }
    struct Pad { void* gc; int32_t id; };
    Pad pads[8]; int np = 0;
    auto last_scan = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    for (;;) {
        auto now = std::chrono::steady_clock::now();
        s.Pump(); s.Update();
        if (now - last_scan > std::chrono::seconds(1)) {
            last_scan = now;
            for (int i = 0; i < np;) if (!s.Attached(pads[i].gc)) { fprintf(stderr, "[pad] controller removed\n"); s.Close(pads[i].gc); pads[i] = pads[--np]; } else i++;
            int nj = s.NumJoysticks(); static int lastnj = -2;
            if (nj != lastnj) {
                lastnj = nj; fprintf(stderr, "[pad] SDL sees %d joystick(s) (%s)\n", nj, s.Err());
                for (int i = 0; i < nj; i++) fprintf(stderr, "[pad]   #%d %s, game controller mapping: %s\n", i, s.JoyName(i) ? s.JoyName(i) : "?", s.IsGameController(i) ? "yes" : "NO");
            }
            for (int i = 0, n = nj; i < n && np < 8; i++) {
                if (!s.IsGameController(i)) continue;
                int32_t id = s.DeviceInstanceId(i); bool have = false;
                for (int k = 0; k < np; k++) if (pads[k].id == id) have = true;
                if (have) continue;
                void* gc = s.Open(i); if (!gc) continue;
                pads[np++] = { gc, s.InstanceId(s.GetJoystick(gc)) };
                fprintf(stderr, "[pad] controller connected: %s\n", s.Name(gc) ? s.Name(gc) : "?");
            }
        }
        uint32_t m = 0; auto set = [&](int bit) { if (bit >= 0 && bit < 32) m |= 1u << bit; };
        for (int i = 0; i < np; i++) {
            void* gc = pads[i].gc; auto B = [&](int b) { return s.Button(gc, b) != 0; };
            if (B(0)) set(g_cfg.a); if (B(1)) set(g_cfg.b); if (B(2)) set(g_cfg.x); if (B(3)) set(g_cfg.y); if (B(6)) set(g_cfg.start);   // the View / Back button opens the in-game menu instead of reaching the game
            if (B(7)) set(g_cfg.lstick); if (B(8)) set(g_cfg.rstick); if (B(9)) set(g_cfg.lb); if (B(10)) set(g_cfg.rb);
            int lx = s.Axis(gc, 0), ly = s.Axis(gc, 1); if (g_cfg.stick_flip_y) ly = -ly; int lt = s.Axis(gc, 4), rt = s.Axis(gc, 5);
            if (B(13) || lx < -g_cfg.deadzone) set(g_cfg.dir_left);
            if (B(14) || lx > g_cfg.deadzone) set(g_cfg.dir_right);
            if (B(g_cfg.stick_flip_y ? 12 : 11)) set(g_cfg.dir_up); if (B(g_cfg.stick_flip_y ? 11 : 12)) set(g_cfg.dir_down);   // the D-pad follows the stick's up/down swap
            if (ly < -g_cfg.deadzone) set(g_cfg.dir_up); if (ly > g_cfg.deadzone) set(g_cfg.dir_down);
            if (lt > 8000) set(g_cfg.lt); if (rt > 8000) set(g_cfg.rt);
            { uint32_t raw = 0; for (int b = 0; b < 15; b++) if (B(b)) raw |= 1u << b;
              if (lx < -g_cfg.deadzone) raw |= 1u << 16; if (lx > g_cfg.deadzone) raw |= 1u << 17; if (ly < -g_cfg.deadzone) raw |= 1u << 18; if (ly > g_cfg.deadzone) raw |= 1u << 19;
              if (lt > 8000) raw |= 1u << 20; if (rt > 8000) raw |= 1u << 21;
              static uint32_t lastraw = 0; static int nraw = 0;
              if (raw != lastraw && nraw < 3000) { nraw++; fprintf(stderr, "[pad] flip %llu controller raw %08x (buttons 0-14, bits16-19 stick, 20-21 triggers)\n", g_flips, raw); } lastraw = raw; }
        }
        {   // the in-game menu
            uint32_t ms = 0;
            for (int i = 0; i < np; i++) {
                void* gc = pads[i].gc; auto B = [&](int b) { return s.Button(gc, b) != 0; };
                int lx = s.Axis(gc, 0), ly = s.Axis(gc, 1);
                if (B(4)) ms |= 1; if (B(0)) ms |= 2; if (B(1)) ms |= 4; if (B(6)) ms |= 8;
                if (B(11) || ly < -g_cfg.deadzone) ms |= 16; if (B(12) || ly > g_cfg.deadzone) ms |= 32;
                if (B(13) || lx < -g_cfg.deadzone) ms |= 64; if (B(14) || lx > g_cfg.deadzone) ms |= 128;
            }
            uint32_t old = g_menu_state.exchange(ms); g_menu_latch |= ms & ~old;
        }
        g_pad = m;
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
}
#endif

void pad_init() {
    std::call_once(g_once, [] {
        load_cfg();
#ifdef _WIN32
        {   // console QuickEdit makes a click in the console window pause the whole program: turn it off
            HANDLE in = GetStdHandle(STD_INPUT_HANDLE); DWORD mode = 0;
            if (in != INVALID_HANDLE_VALUE && GetConsoleMode(in, &mode)) SetConsoleMode(in, (mode & ~ENABLE_QUICK_EDIT_MODE) | ENABLE_EXTENDED_FLAGS);
        }
        std::thread(pad_thread).detach();
#endif
    });
}

uint32_t pad_logical(const uint8_t* k) {
    pad_init();
    static const uint8_t keyfor[18][2] = {                                  // DIK codes per logical button (directions are added below)
        {0x2E, 0}, {0x2D, 0x0E}, {0x2C, 0x39}, {0x1C, 0x9C}, {0, 0}, {0, 0}, {0, 0}, {0, 0},   // C B A Start
        {0x1E, 0}, {0x1F, 0}, {0x20, 0}, {0x21, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0x10, 0}, {0x11, 0} };   // Z Y X D, L R
    uint32_t m = g_pad.load();
    for (int i = 0; i < 18; i++) if ((keyfor[i][0] && k[keyfor[i][0]]) || (keyfor[i][1] && k[keyfor[i][1]])) m |= 1u << i;
    auto dir = [&](int bit, int dik) { if (k[dik] && bit >= 0 && bit < 32) m |= 1u << bit; };
    dir(g_cfg.dir_left, 0xCB); dir(g_cfg.dir_right, 0xCD); dir(g_cfg.dir_up, 0xC8); dir(g_cfg.dir_down, 0xD0);
    static uint32_t lastm = 0; static int shown = 0;
    if (m != lastm && shown < 3000) { shown++; fprintf(stderr, "[pad] flip %llu logical buttons %08x\n", (unsigned long long)g_flips, m); } lastm = m;
    return m;
}

uint32_t pad_menu_state() { pad_init(); return g_menu_state.load(); }
uint32_t pad_menu_edges() { pad_init(); return g_menu_latch.exchange(0); }
