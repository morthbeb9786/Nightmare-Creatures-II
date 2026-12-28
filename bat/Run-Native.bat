@echo off
rem clear test switches left over in this window by earlier versions of this file
set "NMCII_NOCARD="
set "NMCII_FMOV64="
rem Run-Native.bat - runs the translated game so far. It stops at the first OS function that is not written yet and says which.
rem Output is saved in logs\run.log. Needs work\build\nmcii.exe (run Build-Native.bat first).
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
set "PATCHNAME="
if exist patch.txt set /p PATCHNAME=<patch.txt
echo Running patch %PATCHNAME%
set "ROOT=%CD%\..\.."
set "MOD=%ROOT%\GAME\RAW\ce\modules\NC2_WCE.exe"
if not exist logs mkdir logs
if not exist work\build\nmcii.exe (
  echo Not found: work\build\nmcii.exe
  echo Run Build-Native.bat first.
  pause
  cd /d "%~dp0"
  exit /b 1
)
set "NMCII_DISC=%ROOT%\GAME\RAW\disc"
rem If the GAME folder is not there, use the installed copy instead (its memory.bin and disc folder).
set "INST=D:\Work\Test\NMCII\game"
if not exist "%MOD%\memory.bin" if exist "%INST%\memory.bin" (
  echo GAME folder not found, using the installed copy in %INST%
  set "MOD=%INST%"
  set "NMCII_DISC=%INST%\disc"
)
rem Your own disc image (the folder that holds the .gdi). The game plays some of its sound from the disc's CD audio tracks; they are read from here, nothing is copied.
set "NMCII_GDI=E:\Data\Games\Emulators\Roms\Dreamcast\Nightmare Creatures II (USA)"
if exist "%ROOT%\GAME\ROM\*.gdi" set "NMCII_GDI=%ROOT%\GAME\ROM"
rem Development only: if the game freezes inside its own code, the watchdog saves a snapshot of its memory into snapshots\ (it holds game data: never share it).
set "NMCII_HANGSNAP=1"
echo Step 1 of 1: running the game (the window opens in a moment)...
work\build\nmcii.exe "%MOD%\memory.bin" > logs\run.log 2>&1
set "RC=%ERRORLEVEL%"
echo.
echo Exit code %RC%. The log is saved in logs\run.log - you do not need to send it, I can read it.
pause
cd /d "%~dp0"
exit /b 0
