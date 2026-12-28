@echo off
rem Restore-GAME.bat - puts the GAME folder back the way the other bat files expect it.
rem   1. moves your disc dump (the Track .bin files, .cue and .gdi) from GAME\RAW into GAME\ROM
rem   2. unpacks the disc into GAME\RAW\disc
rem   3. opens the Windows CE image and writes the game program (memory.bin) into GAME\RAW\ce
rem Run it in the "x64 Native Tools Command Prompt for VS" (it needs cargo). Nothing is deleted and the disc dump is never changed.
rem The result is game files: it stays on this PC and is never shared or published.
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
set "ROOT=%CD%\..\.."
set "PATCHNAME="
if exist patch.txt set /p PATCHNAME=<patch.txt
echo Running patch %PATCHNAME%
if not exist logs mkdir logs
cargo --version >nul 2>nul
if errorlevel 1 goto nocargo
echo Step 1 of 3: moving the disc dump from GAME\RAW into GAME\ROM ...
if not exist "%ROOT%\GAME\ROM" mkdir "%ROOT%\GAME\ROM"
if exist "%ROOT%\GAME\RAW\*.gdi" move "%ROOT%\GAME\RAW\Nightmare Creatures II*" "%ROOT%\GAME\ROM\" >nul
set "DISC="
for /r "%ROOT%\GAME\ROM" %%f in (*.gdi) do if "%DISC%"=="" set "DISC=%%f"
if "%DISC%"=="" goto nogdi
echo   disc image: %DISC%
echo Step 2 of 3: unpacking the disc into GAME\RAW\disc (a few minutes, please wait) ...
cargo run --release --bin nmcii-recomp -- "%DISC%" "%ROOT%\GAME\RAW\disc" > logs\unpack.log 2>&1
if errorlevel 1 goto failunpack
if not exist "%ROOT%\GAME\RAW\disc\0WINCEOS.BIN" goto failunpack
echo Step 3 of 3: opening the Windows CE image ...
cargo run --release --bin ce_extract -- "%ROOT%\GAME\RAW\disc\0WINCEOS.BIN" "%ROOT%\GAME\RAW\ce" > logs\ce.log 2>&1
if errorlevel 1 goto failce
if not exist "%ROOT%\GAME\RAW\ce\modules\NC2_WCE.exe\memory.bin" goto failce
echo.
echo Done. GAME is back. Next: run bat\Run-Native.bat
goto end
:nocargo
echo cargo did not run. Open the x64 Native Tools Command Prompt for VS and run this again.
goto end
:nogdi
echo No .gdi file was found in GAME\ROM or GAME\RAW. Copy your disc folder into %ROOT%\GAME\ROM and run this again.
goto end
:failunpack
echo The unpack failed. The details are in logs\unpack.log - I can read it.
goto end
:failce
echo Opening the CE image failed. The details are in logs\ce.log - I can read it.
:end
pause
cd /d "%~dp0"
exit /b 0
