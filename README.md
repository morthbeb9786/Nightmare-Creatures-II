# NMCII: a static recompilation for Windows

A static recompiler and native Windows runtime for one specific Dreamcast game (see "Supported game" below). It translates the original SH-4 game code into C++ **on your own PC,
from your own copy of the game**, and runs it with its own DirectDraw / Direct3D layer, DirectSound audio, movie playback and keyboard / controller input.

**This repository contains no game data and no game artwork.** You need a legally obtained copy of the game as a disc image you own. The translated game code is created on your PC and is never part
of any download from this project.

This project is not affiliated with, endorsed by or connected to Sega, Microsoft, Kalisto or the owners of the game. All trademarks belong to their owners.

## Supported game

Nightmare Creatures II, the Dreamcast version (a Windows CE game built with the Sega Dragon SDK), as a `.gdi` dump of a disc you own. Other versions and other platforms are not supported.

## Status

Version **0.7.2**. Movies, menus, sound (including the CD audio tracks), controller rumble, saving and loading all work, and level 1 plays. Expect bugs; reports with the contents of the `logs` folder are very welcome.

## For players

1. Unzip the download and run the launcher.
2. Choose the folder that holds your game disc image, then press Install. The game is built for your PC.
3. When it finishes there is a desktop shortcut (it opens the launcher; press Play). Everything is kept in one folder, `NMCII`: the game, `save`, `logs`, `screenshots`. The install also copies the CD sound tracks from your own disc into `game\cdaudio` (about 230 MB) so the game can play them without the disc folder.

In the game: **Esc** (or the **View** button on a controller) opens the menu: volume, options (fullscreen, resolution, 30 or 60 fps, upscaling, anti-aliasing, rumble), return to game, exit.
**F11** fullscreen, **F12** screenshot (or the Share button on a controller). The game was made for 30 fps; 30 is the default because the original game logic misbehaves at 60 in a few places (for example the pool ledge in level 1).
Controls are listed in `input.cfg`, and display settings (and the volume) are saved in `display.cfg`.

**Updates (from 0.7.2).** The launcher checks the project's GitHub release page when it opens. When a newer version exists the big button says **UPDATE**: it downloads `NMCII-Update.zip` (small, no game data), puts the new files in place and rebuilds the game on your PC, then the button says **Play** again. Your saves and settings are kept and the disc is not needed again (the install keeps the build tools in `NMCII\tools`). **Update file...** uses a zip you downloaded yourself. Installs of 0.7.0 and 0.7.1 did not keep the tools: run the full `NMCII-Setup.zip` once (saves stay).

## For developers

- `src/` : Rust tools: `nmcii-recomp` (unpack the disc image), `ce_extract` (open the Windows CE image), `sh4_survey` and `lift` (translate the SH-4 code to C++)
- `runtime/` : the C++ runtime: Windows CE system layer, DirectDraw / Direct3D, DirectSound, movies, input, pause menu
- `bat/` : build scripts, in the order `Unpack-Disc`, `Extract-CE`, `Survey-Code` (optional), `Lift-Code`, `Build-Native`, `Run-Native`

- **F9** is a debug key for finding drawing faults: it lists every draw of the next frame (state, texture, screen box), the textures they use and a wireframe overview in `logs\capture_NNN`. Do not share those files: they hold game pictures.

Needs: Rust, Visual Studio Build Tools (x64 Native Tools prompt), CMake, Ninja.

## Version History

**Release 0.7.2.** Nightmare Creatures II, a Dreamcast game on Windows CE and the Dragon SDK, now runs as a native Windows program built from your own copy of the disc. The game is translated to C++ on your PC,
and nothing from the game is in this project. Movies, menus, sound and level 1 all play, and saving and loading work.

1. **n1: setup.** Project set up, with a tool that unpacks the Dreamcast disc dump and one that opens the Windows CE image and extracts the game program.
2. **n1: translation.** A surveyor and lifter that turn the game's SH-4 code into C++, and the first Windows runtime: the Windows CE system calls, threads, files, memory and timing.
3. **n1 to n3: graphics and sound.** DirectDraw and Direct3D layers, a software renderer, DirectSound audio, and a GPU (D3D11) renderer with upscaling.
4. **n1 to n3: movies and input.** Intro movies and cutscenes play through a built-in decoder. Keyboard and controller input with an editable `input.cfg`.
5. **n3: milestone.** Movies, cutscenes, menus and level 1 audio all work.
6. **n4: frame rate.** 30 or 60 fps with a separate game-logic clock. The pool-ledge bug turned out to depend on the frame rate, so 30 fps became the safe default.
7. **n5: game features.** Pause menu on Esc or the controller's View button, with options for fullscreen, resolution, 30/60 fps, upscaling, anti-aliasing and anisotropic filtering, all saved to `display.cfg`.
8. **n5: memory card.** The game's memory card works: detect, select, create, read, write, delete and list, stored in a `.vmu` file.
9. **n5: crash hunt.** Crash dumps, heap marks, soft handling of stray memory reads, and the first real cause of the Load Game crash: the game read leftover data from reused memory, so reused blocks are now cleared on allocation.
10. **n5: Load Game fixed.** The level 1 movie surface was being overrun by about 4.7 MB, which trampled the saved position. Giving that surface a 16 MB block fixed the spawn spot, the missing axe and the hanging in mid-air. Loading a second time is fine too.
11. **n5: music.** A flat boost and an automatic gain were tried, then measured. The level music is about as loud as the cutscene music, so it is left as the game has it.
12. **n6: publishing.** Launcher with game-folder selection and Install, debug logging removed, licence and notices added.
13. **n6: stutter and skull.** A half-second stutter (a thread wake-up that was missed) is fixed. The skull item now shows the frozen enemy in icy blue where you hit it, with its pose held, and it shatters when you hit it or when the timer runs out.
14. **n6: game icon.** The axe icon (by Wayne, used with permission) is on the game, the launcher and the desktop shortcut.
15. **n6: controller rumble.** The Dreamcast Jump Pack rumble now drives the real controller. We added our own rumble for combat, breaking boxes and doors, water, climbing and landing.
16. **n6: CD audio.** The game plays some of its sound (the opening scene and the enemy introductions) as CD audio tracks. The runtime now answers the game's CD drive commands and plays the tracks from your own disc. This fixed the sounds that were missing near the start of level 1. The install copies the disc's CD tracks into your NMCII folder (`game\cdaudio`); nothing from the disc is in this project.
17. **n6: options.** A Rumble option (Enhanced, Game default or Off) in the in-game options, and the menu now matches the launcher's artwork.
18. **n6: clean-up.** The developer tools are gone: the test keys, the memory trace and function profile, the timing log, and the dumps of sounds, textures and frames. The game now writes only `logs\run.log`, your saves and the screenshots you ask for (F12). If the game freezes inside its own code, the log says what it was doing.
19. **n6: glowing things drawn last.** The game sends its glowing (additive) pictures before the walls, and the Dreamcast always draws them after everything solid. We now do the same. This brings back the burning ball in the pickups, the glint on the weapon and the gleam on the menu axe, which the walls had been painting over.
20. **n6: screenshots.** F12 still takes a screenshot. So does the controller's Share button (Capture on a Switch pad, touchpad press on a PlayStation pad), and the pause menu has a Take Screenshot line. A short beep says it worked.
21. **n6: launcher updates.** The launcher checks GitHub for a newer release and the big button becomes UPDATE: it downloads `NMCII-Update.zip`, puts the new files in the kept tools folder and rebuilds the game on your PC with no disc needed, then goes back to Play. "Update file..." uses a zip you already have. The install now keeps its build tools (`NMCII\tools`), and the desktop shortcut opens the launcher. `Make-Update.bat` builds the update zip (`Make-Release.bat` runs it).
22. **n6: volume.** A Volume slider on the top level of the pause menu (Left / Right, steps of 5, saved in `display.cfg`); the Take Screenshot line is gone from the menu (F12 and the controller's Share button remain). It is a master volume over everything the game plays (effects, music, movies and CD tracks), on a percent-squared curve because the ear hears loudness that way.

Known issues: 60 fps has the pool-ledge bug, and the game's other CD sounds (beyond the opening scenes) have not all been checked. Rarely the game can freeze (seen about twice in two full levels): close it and reload your save, and save often.

## Legal

Licensed under the MIT licence (LICENSE), third-party parts in NOTICE.md. Do not share the translated output (`work/`), your game files, your saves, snapshots or screenshots.
Nobody here is giving legal advice: check the rules where you live.
