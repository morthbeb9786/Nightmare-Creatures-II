#include "movie.h"
#include "display.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include <chrono>
#include <mutex>
#include <vector>
#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg.h"

namespace {
std::mutex mu;
std::string g_path;            // newest movie the guest opened
std::string g_loaded;          // movie the decoder currently holds
std::vector<uint8_t> g_es;     // video elementary stream (kept alive for the decoder)
plm_video_t* g_vid = nullptr;
plm_buffer_t* g_buf = nullptr;
double g_fps = 30.0;
std::chrono::steady_clock::time_point g_t0; bool g_started = false; std::chrono::steady_clock::time_point g_last_req{};
bool g_eof = false, g_done = false;   // g_done: 'finished' has been reported to the game once
long g_shown = 0;              // number of frames decoded so far
std::vector<uint8_t> g_last; int g_w = 0, g_h = 0;

// MPEG program stream -> video elementary stream (stream id 0xE0). Handles MPEG-1 and MPEG-2 style packs and PES headers.
bool demux_video(const std::string& path, std::vector<uint8_t>& es) {
    FILE* f = fopen(path.c_str(), "rb"); if (!f) return false;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> d(n); if (fread(d.data(), 1, n, f) != (size_t)n) { fclose(f); return false; } fclose(f);
    es.clear(); es.reserve(n);
    long i = 0;
    while (i + 6 < n) {
        if (!(d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1)) { i++; continue; }
        uint8_t sid = d[i + 3];
        if (sid == 0xba) { if ((d[i + 4] >> 6) == 1) i += 14 + (d[i + 13] & 7); else i += 12; }
        else if (sid >= 0xbc) {
            long L = (d[i + 4] << 8) | d[i + 5], end = i + 6 + L; if (end > n) end = n;
            if (sid == 0xe0) {
                long j = i + 6, p;
                if ((d[j] >> 6) == 2) p = j + 3 + d[j + 2];
                else {
                    while (j < end && d[j] == 0xff) j++;
                    if ((d[j] >> 6) == 1) j += 2;
                    if ((d[j] >> 4) == 2) j += 5; else if ((d[j] >> 4) == 3) j += 10; else j += 1;
                    p = j;
                }
                if (p < end) es.insert(es.end(), d.begin() + p, d.begin() + end);
            }
            i = end;
        } else i += 4;
    }
    return !es.empty();
}

void unload() {
    if (g_vid) { plm_video_destroy(g_vid); g_vid = nullptr; g_buf = nullptr; }   // destroys the buffer too
    if (g_vid && !g_eof) fprintf(stderr, "[movie] stopped by the game after %ld frames\n", g_shown);
    g_es.clear(); g_started = false; g_eof = false; g_done = false; g_shown = 0; g_last.clear(); g_w = g_h = 0; g_loaded.clear();
}
bool load(const std::string& path) {
    unload();
    if (!demux_video(path, g_es)) { fprintf(stderr, "[movie] cannot read %s\n", path.c_str()); return false; }
    g_buf = plm_buffer_create_with_memory(g_es.data(), g_es.size(), 0);
    g_vid = plm_video_create_with_buffer(g_buf, 1);
    if (!plm_video_has_header(g_vid)) { fprintf(stderr, "[movie] no MPEG-1 video header in %s\n", path.c_str()); unload(); return false; }
    g_fps = plm_video_get_framerate(g_vid); if (g_fps < 1) g_fps = 30;
    g_loaded = path;
    fprintf(stderr, "[movie] host decoding %s: %dx%d @ %.2f fps\n", path.c_str(), plm_video_get_width(g_vid), plm_video_get_height(g_vid), g_fps);
    return true;
}
}

std::string g_last_movie;
void movie_note_open(const std::string& host_path) {
    g_last_movie = host_path;
    std::lock_guard<std::mutex> lk(mu);
    g_path = host_path; g_loaded.clear(); g_done = false;     // a movie opened again starts from the beginning
}

int movie_override_state() {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_vid || !g_started || g_path != g_loaded) return -1;
    if (g_done) return -1;                       // the game now runs its own stop sequence on the real state
    if (g_eof) { g_done = true; return 6; }
    return 4;
}

bool movie_current_frame(std::vector<uint8_t>& rgb, int& w, int& h, long& serial) {
    struct T { std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now(); ~T() { g_perf_movie_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); } } timer;
    std::lock_guard<std::mutex> lk(mu);
    if (g_path.empty()) return false;
    g_last_req = std::chrono::steady_clock::now();
    if (g_path != g_loaded && !load(g_path)) { g_path.clear(); return false; }
    auto now = std::chrono::steady_clock::now();
    if (!g_started) { g_started = true; g_t0 = now; }
    long want = (long)(std::chrono::duration<double>(now - g_t0).count() * g_fps) + 1;
    while (!g_eof && g_shown < want) {
        plm_frame_t* fr = plm_video_decode(g_vid);
        if (!fr) { g_eof = true; fprintf(stderr, "[movie] host decoder reached the end after %ld frames\n", g_shown); break; }                         // end of movie: keep the last picture
        g_shown++; g_w = fr->width; g_h = fr->height;
        g_last.resize((size_t)g_w * g_h * 3);
        plm_frame_to_rgb(fr, g_last.data(), g_w * 3);
    }
    if (g_last.empty()) return false;
    w = g_w; h = g_h;
    if (serial != g_shown || g_path != g_loaded) { rgb = g_last; serial = g_shown; }
    return true;
}

void movie_shift_time(std::chrono::steady_clock::duration d) {      // the pause menu was open: the movie did not run meanwhile
    std::lock_guard<std::mutex> lk(mu);
    if (g_started) g_t0 += d;
    g_last_req += d;
}

bool movie_playing() {
    std::lock_guard<std::mutex> lk(mu);
    // playing = the game asked for a movie frame within the last 300 ms (it stops asking when the movie is over or abandoned)
    return g_vid && g_started && !g_eof && std::chrono::steady_clock::now() - g_last_req < std::chrono::milliseconds(300);
}

std::string movie_describe() {
    std::lock_guard<std::mutex> lk(mu);
    char b[160]; snprintf(b, sizeof b, "host frames shown %ld, eof=%d, started=%d, loaded=%d", g_shown, (int)g_eof, (int)g_started, (int)(g_vid != nullptr));
    return b;
}
