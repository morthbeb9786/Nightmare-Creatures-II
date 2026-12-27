@echo off
rem Unpack-Disc.bat - reads the Dreamcast disc dump and writes its files to GAME\RAW\disc (next to GAME\ROM).
rem Run it in the "x64 Native Tools Command Prompt for VS". The disc dump itself is never changed.
rem If your .gdi is not under GAME\ROM, put its full path on the DISC line below.
set "DISC="
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
set "ROOT=%CD%\..\.."
if not exist logs mkdir logs
if "%DISC%"=="" for /r "%ROOT%\GAME\ROM" %%f in (*.gdi) do if "%DISC%"=="" set "DISC=%%f"
if "%DISC%"=="" (
  echo No .gdi file was found under %ROOT%\GAME\ROM
  echo Copy the disc folder there, or put the full path of the .gdi on the DISC line in this file.
  pause
  cd /d "%~dp0"
  exit /b 1
)
echo Disc: %DISC%
echo Output: %ROOT%\GAME\RAW\disc
cargo --version >nul 2>nul
if errorlevel 1 (
  echo cargo did not run. Open the x64 Native Tools Command Prompt for VS and try again.
  pause
  cd /d "%~dp0"
  exit /b 1
)
cargo run --release --bin nmcii-recomp -- "%DISC%" "%ROOT%\GAME\RAW\disc" %1 > logs\unpack.log 2>&1
set "RC=%ERRORLEVEL%"
type logs\unpack.log
if not "%RC%"=="0" (
  echo.
  echo The unpack failed. The text above is also saved in logs\unpack.log - send it to me.
  pause
  cd /d "%~dp0"
  exit /b 1
)
echo.
echo Done. Tell me and I will read GAME\RAW\disc\disc-info.txt and file-list.txt myself.
pause
cd /d "%~dp0"
exit /b 0
