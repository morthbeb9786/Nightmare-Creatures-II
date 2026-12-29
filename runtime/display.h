// display.h: shows the finished picture (565 pixels) in a window. Our own code.
#pragma once
#include <cstdint>
void display_present(const uint8_t* rgb565, int pitch, int w, int h);
void display_present_gpu();           // the GPU renderer finished drawing this frame: show it (and do screenshots, fps)
void display_ensure_window();         // create the window now (it is otherwise created at the first software frame)
void display_request_screenshot();      // take a screenshot of the next frame (the menu entry and the controller button use this; F12 does the same)
void input_keys(uint8_t* dik256);   // DirectInput style keyboard state

inline double g_perf_draw_ms = 0; inline unsigned long long g_perf_draws = 0, g_perf_verts = 0;   // per-second perf line (shown by display.cpp)
inline double g_perf_movie_ms = 0, g_perf_blt_ms = 0, g_perf_sleep_ms = 0;   // movie decode, surface blits, frame-limiter sleep

// in-game menu helpers (keyboard state of the game window, fullscreen and window size changes made from the menu)
bool display_have_focus();
bool display_key_down(int vk);
bool display_key_pressed_since(int vk);
bool display_is_fullscreen();
void display_set_fullscreen(bool on);
void display_set_window_height(int h);
int display_max_window_height();
