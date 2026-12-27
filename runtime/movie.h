// Host-side movie playback for the game's .SFD cut-scenes.
// The game's own software video decoder is not reproduced faithfully yet, so the pictures it
// hands to the display are replaced by frames decoded here from the very same file (MPEG-1 video).
#pragma once
#include <chrono>
#include <string>
#include <vector>
#include <cstdint>
void movie_note_open(const std::string& host_path);                 // call when the guest opens a .SFD
// Fills rgb (w*h*3 bytes, RGB888) with the frame that should be on screen now. False if no movie is active.
// 'serial' identifies the frame the caller already holds; when it is still current, rgb is left untouched.
bool movie_current_frame(std::vector<uint8_t>& rgb, int& w, int& h, long& serial);
// The game's own decoder stalls, so its idea of 'the movie is over' is wrong. While the host decoder is still
// playing, the game's movie-status query (SFD_GetStat) is answered with 'playing' (4); once the host decoder has
// reached the end of the file it is answered with 'finished' (6). Returns -1 when the host is not involved.
int movie_override_state();
bool movie_playing();           // a host-decoded movie is on screen (the game feeds the movie sound once per frame, so it needs the 60 Hz frame rate)
std::string movie_describe();   // for the log
void movie_shift_time(std::chrono::steady_clock::duration d);   // move the movie's start forward by the time the game was paused
