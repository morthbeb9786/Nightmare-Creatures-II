# NMCII: to do

Work planned after 0.7.0. Numbers are only for reference.

## Next

1. **Level 2 hang.** Rarely the main game thread stops presenting frames, stuck in the game's own pool code. With NMCII_HANGSNAP=1 (set by `Run-Native.bat`) the watchdog saves `snapshots\snap_NNN.bin`.
2. **Axe gleam** is missing in some later cases (not reproduced yet).
3. **Other CD sounds.** Stop, pause and looping CD sounds are written but have not been seen in the game yet. Look for `[cd] PLAY` lines as the levels are played.
4. **Small icon.** A bolder-splatter axe for 16 and 32 px, if wanted.

## Housekeeping

5. After each change: run `Make-Source.bat` and `Update-Git.bat`, then commit and push in GitHub Desktop.
6. Keep the README version history and known issues up to date.

## Done in 0.7.0

- Clean-up pass (developer keys, loggers and dumps removed), game icon, controller rumble (with Enhanced / Game default / Off), CD audio (the opening scene and enemy introductions; the install copies the tracks from the player's own disc), the options menu in the launcher's style.

## Known and accepted

- 60 fps has the pool-ledge bug in level 1 (the original game's logic misbehaves at 60). 30 fps is the default.
