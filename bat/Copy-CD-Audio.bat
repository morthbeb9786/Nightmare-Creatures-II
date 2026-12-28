@echo off
rem Copy-CD-Audio.bat - copies the CD audio tracks of your own disc image into GAME\RAW\cdaudio, so the game can play its CD sounds without the disc folder.
rem This is what the launcher does during an install. It stays on this PC and is never shared or published. Needs work\build\nmcii.exe (Build-Native.bat).
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
set "ROOT=%CD%\..\.."
set "PATCHNAME="
if exist patch.txt set /p PATCHNAME=<patch.txt
echo Running patch %PATCHNAME%
set "GDI=E:\Data\Games\Emulators\Roms\Dreamcast\Nightmare Creatures II (USA)"
if exist "%ROOT%\GAME\ROM\*.gdi" set "GDI=%ROOT%\GAME\ROM"
if not exist work\build\nmcii.exe goto nobuild
echo Step 1 of 1: copying the CD audio tracks into %ROOT%\GAME\RAW\cdaudio (about 230 MB, a few seconds) ...
work\build\nmcii.exe --copy-cd-audio "%GDI%" "%ROOT%\GAME\RAW\cdaudio"
echo.
echo Done. Now run Run-Native.bat: the log line [cd] PLAY should name cdaudio\track48.raw.
goto end
:nobuild
echo Not found: work\build\nmcii.exe - run Build-Native.bat first.
:end
pause
cd /d "%~dp0"
exit /b 0
