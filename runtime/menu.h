// menu.h: the in-game pause menu (Esc or the controller's View button). Our own code.
#pragma once
bool menu_requested();   // the player pressed Esc or the controller's View button (call once per frame, from the game thread)
void menu_run();         // shows the menu and returns when the player closes it; the caller pauses sound, clock and movies around it
