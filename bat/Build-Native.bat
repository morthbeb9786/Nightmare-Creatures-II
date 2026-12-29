@echo off
rem Build-Native.bat - compiles the translated game (work\gen) together with the runtime into work\build\nmcii.exe.
rem Run it in the x64 Native Tools Command Prompt for VS, after Lift-Code.bat. The first build takes several minutes.
rem The other bat files leave a variable called RC behind in this window; CMake reads RC as the resource compiler, so clear it.
set "RC="
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
set "PATCHNAME="
if exist patch.txt set /p PATCHNAME=<patch.txt
echo ==== Building patch %PATCHNAME% ====
if exist work\build\nmcii_native.exe del /q work\build\nmcii_native.exe
rem If the project folder was renamed or copied, the old build folder points at the old place: start it fresh.
set "OLDROOT="
if exist work\build\root.txt set /p OLDROOT=<work\build\root.txt
if exist work\build\CMakeCache.txt if /i not "%OLDROOT%"=="%CD%" (
  echo Project folder changed since the last build: starting a fresh build folder.
  rmdir /s /q work\build
)
if not exist logs mkdir logs
if not exist work\gen\table.cpp (
  echo Not found: work\gen\table.cpp
  echo Run Lift-Code.bat first.
  pause
  cd /d "%~dp0"
  exit /b 1
)
set "GEN=%CD:\=/%/work/gen"
echo [1/3] Configuring (cmake)...
cmake -S runtime -B work\build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGEN_DIR="%GEN%" > logs\build.log 2>&1
if errorlevel 1 goto failed
> work\build\root.txt echo %CD%
echo [2/3] Compiling. The count below moves as each file finishes (the first build takes several minutes)...
if exist work\build\rc.txt del /q work\build\rc.txt
start "" /b cmd /c "cmake --build work\build >> logs\build.log 2>&1 && (echo ok> work\build\rc.txt) || (echo fail> work\build\rc.txt)"
set "SHOWN="
:waitbuild
timeout /t 2 /nobreak >nul
set "LAST="
for /f "delims=" %%L in ('findstr /r /c:"^\[[0-9]*/[0-9]*\]" logs\build.log 2^>nul') do set "LAST=%%L"
if defined LAST if not "%LAST%"=="%SHOWN%" (
  echo   %LAST:~0,110%
  set "SHOWN=%LAST%"
)
if not exist work\build\rc.txt goto waitbuild
findstr /c:"ok" work\build\rc.txt >nul
if errorlevel 1 goto failed
echo [3/3] Finished.
findstr /i /c:"error" /c:"Linking" logs\build.log
echo.
echo Done. Built work\build\nmcii.exe. Next: Run-Native.bat
pause
cd /d "%~dp0"
exit /b 0
:failed
type logs\build.log
echo.
echo The build failed. The text above is also saved in logs\build.log - send it to me.
pause
cd /d "%~dp0"
exit /b 1
