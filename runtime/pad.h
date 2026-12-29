// pad.h: the game's logical pad buttons, filled from the keyboard and from game controllers.
// This file is our own code and contains nothing from any game.
#pragma once
#include <cstdint>
void pad_init();                             // reads input.cfg and starts the controller thread (safe to call more than once)
uint32_t pad_logical(const uint8_t* dik256); // bit i set = the game's logical button i is down (keyboard state in, controllers added)
uint32_t pad_menu_state();                    // controller buttons for the in-game menu now: bit 0 View/Back, 1 A, 2 B, 3 Start, 4 up, 5 down, 6 left, 7 right
bool pad_shot_edge();                          // true once each time the controller's screenshot button (Share / Capture / Mic / touchpad) is pressed
uint32_t pad_menu_edges();                    // the same bits, set if pressed since the last call (then cleared)
void pad_rumble(bool on);                      // controller rumble on (the Dreamcast Jump Pack "start") or off ("stop"); goes to every connected controller
void pad_pulse(uint16_t low, uint16_t high, uint32_t ms);   // one short rumble of our own (combat feel): the light motor, the strong motor, and how long, on every connected controller
void pad_ambient(uint16_t low, uint16_t high);   // a steady low rumble (combat), kept going until called again with 0, 0; pulses play on top of it
