# NMCII: a static recompilation for Windows

A static recompiler and native Windows runtime for one specific Dreamcast game (see "Supported game" below). It translates the original SH-4 game code into C++ **on your own PC,
from your own copy of the game**, and runs it with its own DirectDraw / Direct3D layer, DirectSound audio, movie playback and keyboard / controller input.

**This repository contains no game data and no game artwork.** You need a legally obtained copy of the game as a disc image you own. The translated game code is created on your PC and is never part
of any download from this project.

This project is not affiliated with, endorsed by or connected to Sega, Microsoft, Kalisto or the owners of the game. All trademarks belong to their owners.

## Supported game

Nightmare Creatures II, the Dreamcast version (a Windows CE game built with the Sega Dragon SDK), as a `.gdi` dump of a disc you own. Other versions and other platforms are not supported.

## Status

Movies, menus, sound, saving and loading all work, and level 1 plays. Expect bugs; reports with the contents of the `logs` folder are very welcome.

## For players

1. Unzip the download and run the launcher.
2. Choose the folder that holds your game disc image, then press Install. The game is built for your PC.
3. When it finishes there is a desktop shortcut. Everything is kept in one folder, `NMCII`: the game, `save`, `logs`, `screenshots`.

In the game: **Esc** (or the **View** button on a controller) opens the menu: options (fullscreen, resolution, 30 or 60 fps, upscaling, anti-aliasing), return to game, exit.
**F11** fullscreen, **F12** screenshot. The game was made for 30 fps; 30 is the default because the original game logic misbehaves at 60 in a few places (for example the pool ledge in level 1).
Controls are listed in `input.cfg`, and display settings are saved in `display.cfg`.

## For developers

- `src/` : Rust tools: `nmcii-recomp` (unpack the disc image), `ce_extract` (open the Windows CE image), `sh4_survey` and `lift` (translate the SH-4 code to C++)
- `runtime/` : the C++ runtime: Windows CE system layer, DirectDraw / Direct3D, DirectSound, movies, input, pause menu
- `bat/` : build scripts, in the order `Unpack-Disc`, `Extract-CE`, `Survey-Code` (optional), `Lift-Code`, `Build-Native`, `Run-Native`

Needs: Rust, Visual Studio Build Tools (x64 Native Tools prompt), CMake, Ninja.

## Version History

Nightmare Creatures II, a Dreamcast game on Windows CE and the Dragon SDK, now runs as a native Windows program built from your own copy of the disc. The game is translated to C++ on your PC,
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

Known issues: frame rate drops in level 1 (software rasteriser), the axe gleam is missing, 60 fps has the pool-ledge bug, the level music is quiet, a few sound effects are missing near the start of level 1, and controller rumble is not supported yet.

## Legal

Licensed under the MIT licence (LICENSE), third-party parts in NOTICE.md. Do not share the translated output (`work/`), your game files, your saves or screenshots.
Nobody here is giving legal advice: check the rules where you live.
