// ninjagen.h - writes the Ninja build file for the translated game. Pure text work, no Windows calls (so it can be tested anywhere).
// Everything is relative to the work folder: src/ (the runtime source), gen/ (the translated code), obj/ (objects), nmcii.exe (the result).
// The compiler is called as plain "clang++": the launcher puts the bundled toolchain first on PATH for the build, so no other compiler can be picked up.
#pragma once
#include <string>
#include <vector>

static inline std::string ninja_text(const std::vector<std::string>& runtime_cpp, const std::vector<std::string>& gen_cpp, bool icon = false) {
    const std::string flags = "--target=x86_64-w64-mingw32 -std=gnu++17 -DNDEBUG -w -fno-strict-aliasing -I src -I gen";
    std::string t;
    t += "# written by the NC2 launcher\nninja_required_version = 1.5\n";
    t += "rule cxx_rt\n  command = clang++ " + flags + " -O2 -c $in -o $out\n  description = compile $in\n";     // the hand written runtime: full optimisation
    t += "rule cxx_gen\n  command = clang++ " + flags + " -O1 -c $in -o $out\n  description = compile $in\n";    // the translated game: -O1 keeps the compile time down
    t += "rule link\n  command = clang++ --target=x86_64-w64-mingw32 -static -pthread -o $out $in -lkernel32 -luser32 -lgdi32 -lwinspool -lshell32 -lole32 -loleaut32 -luuid -lcomdlg32 -ladvapi32\n  description = link $out\n";
    std::string objs;
    for (const auto& f : runtime_cpp) { std::string o = "obj/rt_" + f.substr(0, f.rfind('.')) + ".o"; t += "build " + o + ": cxx_rt src/" + f + "\n"; objs += " " + o; }
    for (const auto& f : gen_cpp)     { std::string o = "obj/gen_" + f.substr(0, f.rfind('.')) + ".o"; t += "build " + o + ": cxx_gen gen/" + f + "\n"; objs += " " + o; }
    if (icon) objs += " obj/nmcii_res.o";       // the game icon, already compiled by the launcher (a plain input file)
    t += "build nmcii.exe: link" + objs + "\ndefault nmcii.exe\n";
    return t;
}
