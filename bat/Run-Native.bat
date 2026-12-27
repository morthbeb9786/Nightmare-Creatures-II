@echo off
rem clear test switches left over in this window by earlier versions of this file
set "NMCII_NOCARD="
set "NMCII_FMOV64="
rem Run-Native.bat - runs the translated game so far. It stops at the first OS function that is not written yet and says which.
rem Output is saved in logs\run.log. Needs work\build\nmcii.exe (run Build-Native.bat first).
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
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
if not exist logs\frames mkdir logs\frames
rem set "NMCII_DUMP=60,900,1800,2200,2600,3000,4000,5000"
rem Diagnostics for the menu picture: logs the draw calls from flip 2000 and saves the textures they use (decoded) into logs\frames.
rem set "NMCII_DRAWLOG_FROM=2000"
rem set "NMCII_TEXDUMP=1"
rem set "NMCII_MATHLOG=1"
set "NMCII_DUMP_DIR=%CD%\logs\frames"
set NC2_TRACE=1
rem Experiment: every game thread keeps its own read position in a file (the level loader thread and the main thread both read the level file).
rem Logs every file read with the thread that made it (helps me see how the two loader threads interleave).
work\build\nmcii.exe "%MOD%\memory.bin" > logs\run.log 2>&1
set "RC=%ERRORLEVEL%"
echo.
echo Exit code %RC%. The log is saved in logs\run.log - you do not need to send it, I can read it.
pause
cd /d "%~dp0"
exit /b 0
