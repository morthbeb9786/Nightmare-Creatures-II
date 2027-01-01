// gpu.h: the Direct3D 11 side of the picture: settings (display.cfg), the high resolution renderer and the presenter. Our own code.
// On systems without Direct3D 11 (the Linux test build) everything here is a stub and the software renderer is used.
#pragma once
#include <cstdint>

struct DispCfg {
    int fullscreen = 0, win_h = 1440, filter = 2, vsync = 0, gpu_present = 1;           // window and final scaling
    int renderer = 1, render_h = 1440, msaa = 4, aniso = 16, tex_filter = 1, mipmaps = 1;   // the GPU renderer
    int depth_mode = 1, debug_view = 0, fps_limit = 60, logic_hz = 0, fps_movie = 60;                                                       // depth: 0 per pixel (SV_Depth), 1 per vertex; debug_view 1 = show depth as grey
    int rumble = 2;                                                                     // controller rumble: 0 off, 1 game default (only what the game itself asks for), 2 enhanced (the game's plus our combat, water and climbing rumble)
    int volume = 100;                                                                   // master volume in percent (0..100), set in the options menu
    int upscaler = 1, sharpness = 4;                                                    // final scaling: 0 plain bilinear, 1 edge-directed upscale + contrast adaptive sharpening (0..10)
};
const DispCfg& display_cfg();          // reads display.cfg once
DispCfg& display_cfg_mut();            // the same settings, writable (the in-game menu changes them)
bool display_cfg_save();               // writes the settings back into display.cfg (other lines and comments stay)

// ---- what the Direct3D emulation hands over (all in the 640x480 style pixel space of the game's back buffer) ----
struct GpuState {
    bool zenable, zwrite, ablend, atest; bool colorwrite = true;
    int zfunc, srcblend, dstblend, aref, afunc, cull;
    uint32_t tfactor; int colorop, colorarg1, colorarg2, alphaop, alphaarg1, alphaarg2; int addr;
};
struct GpuVert { float x, y, rhw, u, v; uint32_t col; };
struct GpuTexSrc {                      // where a texture lives (guest memory) and how to read it
    const void* key = nullptr; const uint8_t* mem = nullptr; int w = 0, h = 0, pitch = 0; uint32_t pf[8] = {};
    bool movie = false; const uint16_t* pix565 = nullptr; long serial = 0;   // movie: a host decoded RGB565 picture instead of guest memory
};

bool gpu_render_active();                                  // true when triangles should go to the GPU (starts the window and device on first use)
void gpu_set_logical(int w, int h);                        // size of the game's back buffer
void gpu_tri(const GpuState& s, const GpuTexSrc* tex, const GpuVert* v3, int cx0, int cy0, int cx1, int cy1);   // clip rectangle in game pixels
void gpu_clear(bool color, bool depth, uint32_t argb, int x0, int y0, int x1, int y1);
void gpu_end_frame();                                      // draw everything recorded this frame, resolve, show it
void gpu_forget_texture(const void* key);                  // the game released this texture: drop the graphics card copy (freed after the current frame is drawn)
bool gpu_save_screenshot(const char* bmp_path);            // the last finished frame at the render resolution
const char* gpu_describe();                                // one line for the log

// presenter (software frames, used when the GPU renderer is off)
bool gpu_present_ready();
void gpu_present_software(const uint32_t* bgra, int w, int h, void* hwnd);
bool gpu_window_init(void* hwnd);                          // window thread: create the device and swap chain
void gpu_note_resize();
void gpu_repaint();                                        // redraw the last frame (window exposed or resized)

// ---- in-game menu support ----
void gpu_apply_settings();                                 // after render_h / msaa / anisotropy / texture_filter changed: rebuild what depends on them and redraw the last frame
void gpu_set_overlay(const uint32_t* premul_rgba, int w, int h, int x, int y, float dim);   // picture drawn over the window (premultiplied RGBA bytes); dim darkens everything under it; null = off
void gpu_client_size(int& w, int& h);                      // size of the window's drawing area
void gpu_present_again();                                  // show the last frame (and the overlay) again
bool gpu_overlay_available();                           // true when the menu picture can be shown (Direct3D presenter and its post shaders are up)
