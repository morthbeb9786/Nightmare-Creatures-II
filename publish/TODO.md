# NMCII: to do

Work planned after 0.7.2. Numbers are only for reference.

## Next

1. **Level 2 hang.** Rarely the main game thread stops presenting frames, stuck in the game's own pool code. With NMCII_HANGSNAP=1 (set by `Run-Native.bat`) the watchdog saves `snapshots\snap_NNN.bin`.
2. **Other CD sounds.** Stop, pause and looping CD sounds are written but have not been seen in the game yet. Look for `[cd] PLAY` lines as the levels are played.
3. **Small icon.** A bolder-splatter axe for 16 and 32 px, if wanted.

## Housekeeping

4. After each change: run `Make-Source.bat` and `Update-Git.bat`, then commit and push in GitHub Desktop.
5. Keep the README version history and known issues up to date.

## Done in 0.7.2

- Launcher updates: the launcher checks GitHub; the big button becomes UPDATE (download `NMCII-Update.zip`, put the files in place, rebuild) and is PLAY again when it finishes. "Update file..." for a zip downloaded by hand. The install keeps `NMCII\tools`; the desktop shortcut opens the launcher. `Make-Update.bat` builds the zip.
- Volume slider on the top level of the pause menu (master volume, saved in `display.cfg`). The Take Screenshot line is gone from the menu (F12 and the Share button remain).

## Done in 0.7.1

- Glowing (additive) draws now go after the solid ones, as on the Dreamcast: the pickups show their burning ball again, and the axe and weapon gleams are back.
- Screenshot button on the controller and a Take Screenshot line in the pause menu (F12 kept), with a beep.
- A developer key, F9, lists the next frame's draws in `logs\capture_NNN` for chasing drawing faults.

## Done in 0.7.0

- Clean-up pass (developer keys, loggers and dumps removed), game icon, controller rumble (with Enhanced / Game default / Off), CD audio (the opening scene and enemy introductions; the install copies the tracks from the player's own disc), the options menu in the launcher's style.

## Known and accepted

- 60 fps has the pool-ledge bug in level 1 (the original game's logic misbehaves at 60). 30 fps is the default.
