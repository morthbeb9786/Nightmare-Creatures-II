@echo off
rem Build-Launcher.bat - compiles launcher\launcher.cpp into release\NMCII Launcher.exe.
rem It uses the same bundled clang toolchain (llvm-mingw) as the Mario launcher, so no Visual Studio prompt is needed.
rem If you moved the toolchain, change the TOOLCHAIN line. "Build-Launcher.bat nopause" is used by Make-Release.bat.
set "TOOLCHAIN=D:\Work\NSMBUD\recomp\nsmbud-recomp-m7\toolchain"
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
if exist patch.txt (set /p PATCH=<patch.txt) else set "PATCH=unknown"
echo ==== Running patch %PATCH% ====
if not exist "%TOOLCHAIN%\bin\clang++.exe" (
  echo Not found: %TOOLCHAIN%\bin\clang++.exe
  echo Change the TOOLCHAIN line at the top of this file to the folder that holds the compiler.
  if /i not "%1"=="nopause" pause
  cd /d "%~dp0"
  exit /b 1
)
if not exist logs mkdir logs
if not exist release mkdir release
if exist "release\NMCII Launcher.exe" del /q "release\NMCII Launcher.exe"
set "ROOT=%CD%"
pushd launcher
set "RES="
echo [1/2] Adding the icon...
"%TOOLCHAIN%\bin\llvm-windres.exe" launcher.rc -O coff -o "%ROOT%\logs\launcher_res.o" > "%ROOT%\logs\launcher-build.log" 2>&1
if errorlevel 1 (echo       The icon could not be added, the launcher will have the plain icon.) else set "RES=%ROOT%\logs\launcher_res.o"
echo [2/2] Compiling the launcher (about a minute)...
"%TOOLCHAIN%\bin\clang++.exe" --target=x86_64-w64-mingw32 -std=gnu++17 -O2 -w -I. -municode -mwindows -static -o "%ROOT%\release\NMCII Launcher.exe" launcher.cpp %RES% -lgdiplus -lmsimg32 -lshlwapi -lole32 -luuid -lshell32 -ladvapi32 -luser32 -lgdi32 -lwinhttp -lcomdlg32 >> "%ROOT%\logs\launcher-build.log" 2>&1
set "RC=%ERRORLEVEL%"
popd
if not "%RC%"=="0" (
  echo.
  echo The launcher did not build. The text is in logs\launcher-build.log - send it to me.
  if /i not "%1"=="nopause" pause
  cd /d "%~dp0"
  exit /b 1
)
echo.
echo Done: release\NMCII Launcher.exe  (patch %PATCH%). The versions are shown in the launcher window, top left.
if /i not "%1"=="nopause" pause
cd /d "%~dp0"
exit /b 0
