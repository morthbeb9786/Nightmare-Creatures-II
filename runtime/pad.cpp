// pad.cpp: keyboard and game controller input for the translated game. Controllers (Xbox, PlayStation 4/5, Switch Pro and
// anything else SDL2 knows) are read through SDL2.dll, loaded at run time: if the DLL is missing the game simply runs with the keyboard.
// This file is our own code and contains nothing from any game.
#include "gpu.h"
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
static std::atomic<bool> g_shot_latch{false};   // the controller screenshot button was pressed (cleared by pad_shot_edge)
static std::atomic<uint32_t> g_menu_state{0}, g_menu_latch{0};   // controller buttons for the in-game menu (bit 0 View/Back, 1 A, 2 B, 3 Start, 4 up, 5 down, 6 left, 7 right); latch = pressed since last read
static std::once_flag g_once;
// Rumble: the game thread sets a request, the controller thread (which owns SDL) carries it out.
static std::atomic<uint32_t> g_rumble_seq{0}, g_rumble_on{0};
static std::atomic<uint32_t> g_amb_low{0}, g_amb_high{0};
static std::atomic<uint32_t> g_pulse_seq{0}, g_pulse_low{0}, g_pulse_high{0}, g_pulse_ms{0};
static int rumble_ms() { return 250; }
static bool rumble_enabled() { return display_cfg().rumble != 0; }   // the in-game Rumble option (Off turns every kind of rumble off)
static bool rumble_enhanced() { return rumble_enabled() && display_cfg().rumble == 2; }   // our own combat / water / climbing rumble only in "enhanced"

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
    int (*Rumble)(void*, uint16_t, uint16_t, uint32_t);   // optional (SDL 2.0.9 and later)
    int (*HasRumble)(void*);                              // optional (SDL 2.0.18 and later)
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
    *(void**)&s.Rumble = (void*)GetProcAddress(h, "SDL_GameControllerRumble");
    *(void**)&s.HasRumble = (void*)GetProcAddress(h, "SDL_GameControllerHasRumble");
    if (!s.Rumble) fprintf(stderr, "[pad] this SDL2.dll cannot rumble controllers\n");
    s.SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
    s.SetHint("SDL_JOYSTICK_WGI", "0");          // the Windows.Gaming.Input backend only delivers input to the focused window of this thread, so use XInput
    s.SetHint("SDL_JOYSTICK_RAWINPUT", "0");
    // PlayStation 4 / 5 controllers only rumble over Bluetooth when SDL uses their extended reports (SDL leaves that off by default; USB is fine either way).
    // Side effect: other programs that read the pad through DirectInput see it differently until the pad is switched off and on again. NMCII_PS_EXTENDED=0 turns this off.
    { const char* e = getenv("NMCII_PS_EXTENDED"); if (!(e && e[0] == '0')) { s.SetHint("SDL_JOYSTICK_HIDAPI_PS4_RUMBLE", "1"); s.SetHint("SDL_JOYSTICK_HIDAPI_PS5_RUMBLE", "1"); } }
    if (s.Init(0x200 | 0x2000) != 0) { fprintf(stderr, "[pad] SDL_Init failed: keyboard only\n"); return; }
    struct Pad { void* gc; int32_t id; bool tested = false; };
    Pad pads[8]; int np = 0;
    auto last_scan = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    uint64_t pulse_end = 0, amb_sent = 0; bool amb_was_on = false, amb_logged = false;
    for (;;) {
        auto now = std::chrono::steady_clock::now();
        s.Pump(); s.Update();
        {   // rumble requested by the game (the Jump Pack): the strong motor does most of it, the light one adds a little buzz
            static uint32_t seen = 0; uint32_t sq = g_rumble_seq.load();
            if (sq != seen) {
                seen = sq; bool on = g_rumble_on.load() != 0;
                const bool hold_off = on && GetTickCount64() < pulse_end;   // a pulse of ours is playing: do not cut it short
                for (int i = 0; i < np; i++) if (s.Rumble && !hold_off) {
                    int r = on ? s.Rumble(pads[i].gc, 0xB000, 0x6000, (uint32_t)rumble_ms()) : s.Rumble(pads[i].gc, 0, 0, 0);
                }
            }
        }
        {   // a short pulse of our own (hits, attacks)
            static uint32_t pseen = 0; uint32_t ps = g_pulse_seq.load();
            if (ps != pseen) {
                pseen = ps; uint32_t lo = g_pulse_low.load(), hi = g_pulse_high.load(), ms = g_pulse_ms.load();
                for (int i = 0; i < np; i++) if (s.Rumble) s.Rumble(pads[i].gc, (uint16_t)lo, (uint16_t)hi, ms);
                pulse_end = GetTickCount64() + ms; amb_sent = 0;
            }
        }
        {   // the steady low rumble of combat: refreshed every 100 ms while it is wanted, never on top of a pulse
            uint32_t al = g_amb_low.load(), ah = g_amb_high.load(); uint64_t tk = GetTickCount64();
            if ((al || ah) && tk >= pulse_end && tk - amb_sent >= 100) {
                amb_sent = tk; amb_was_on = true;
                for (int i = 0; i < np; i++) if (s.Rumble) s.Rumble(pads[i].gc, (uint16_t)al, (uint16_t)ah, 250);
            } else if (!al && !ah && amb_was_on) {
                amb_was_on = false; amb_sent = 0; amb_logged = false;
                if (tk >= pulse_end) for (int i = 0; i < np; i++) if (s.Rumble) s.Rumble(pads[i].gc, 0, 0, 0);
            }
        }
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
                if (s.HasRumble) fprintf(stderr, "[pad] this controller %s rumble (as SDL sees it)\n", s.HasRumble(gc) ? "supports" : "does NOT support");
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
        {   // the screenshot button: Share on an Xbox Series pad, Capture on a Switch Pro pad, the microphone button or the touchpad press on a PlayStation pad
            bool shot = false;
            for (int i = 0; i < np; i++) { void* gc = pads[i].gc; if (s.Button(gc, 15) != 0 || s.Button(gc, 20) != 0) shot = true; }
            static bool shot_prev = false;
            if (shot && !shot_prev) g_shot_latch = true;
            shot_prev = shot;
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
    return m;
}

void pad_rumble(bool on) {
    if (on && !rumble_enabled()) return;
    pad_init(); g_rumble_on = on ? 1 : 0; g_rumble_seq++;
}

void pad_ambient(uint16_t low, uint16_t high) {
    pad_init(); if (!rumble_enhanced()) { g_amb_low = 0; g_amb_high = 0; return; }
    g_amb_low = low; g_amb_high = high;
}

void pad_pulse(uint16_t low, uint16_t high, uint32_t ms) {
    if (!rumble_enhanced()) return;
    pad_init(); g_pulse_low = low; g_pulse_high = high; g_pulse_ms = ms; g_pulse_seq++;
}

uint32_t pad_menu_state() { pad_init(); return g_menu_state.load(); }
uint32_t pad_menu_edges() { pad_init(); return g_menu_latch.exchange(0); }
bool pad_shot_edge() { pad_init(); return g_shot_latch.exchange(false); }
