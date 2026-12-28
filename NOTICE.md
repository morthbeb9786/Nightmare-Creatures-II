# Third-party parts

This project's own code is under the MIT licence (see LICENSE). It includes or uses the following. Check each licence before you reuse a part.

| Part | Where | Licence |
|---|---|---|
| PL_MPEG (`pl_mpeg.h`), the MPEG-1 decoder used for the movies | `runtime/` (keeps its own header) | MIT |
| SDL2 (`SDL2.dll`, version 2.30.9), controller input, loaded at run time | `runtime/third_party/` | zlib (`SDL2-LICENSE.txt`) |
| Ninja (`ninja.exe`), the build runner | the setup download only | Apache-2.0 |
| llvm-mingw (clang and the Windows headers and libraries), the compiler | the setup download only (`tools/toolchain`, its licence files are inside) | LLVM Apache-2.0 with LLVM exceptions, mingw-w64 licences |

The launcher pictures (`launcher/art`, apart from the icon) were drawn for this project and are covered by the MIT licence.

The axe icon (`launcher/art/icon.ico`, `launcher/art/icon.png`, `runtime/nmcii.ico`) was made by Wayne and is used with permission. It is not covered by the MIT licence.

This project contains no game data, no game artwork and no code from Sega or Microsoft. It is not affiliated with, endorsed by or connected to the owners of the game.
Nobody here is giving legal advice: check the rules where you live.
