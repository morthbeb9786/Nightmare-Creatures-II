@echo off
rem Extract-CE.bat - opens the Windows CE image (0WINCEOS.BIN) from GAME\RAW\disc and writes what is inside it to GAME\RAW\ce.
rem Run it in the x64 Native Tools Command Prompt for VS (or the Developer Command Prompt: same thing).
rem The output holds game-derived files: it stays on this PC and is never shared or published.
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
set "ROOT=%CD%\..\.."
set "IMG=%ROOT%\GAME\RAW\disc\0WINCEOS.BIN"
set "OUTDIR=%ROOT%\GAME\RAW\ce"
if not exist logs mkdir logs
if not exist "%IMG%" (
  echo Not found: %IMG%
  echo Run Unpack-Disc.bat first.
  pause
  cd /d "%~dp0"
  exit /b 1
)
cargo --version >nul 2>nul
if errorlevel 1 (
  echo cargo did not run. Open the x64 Native Tools Command Prompt for VS and try again.
  pause
  cd /d "%~dp0"
  exit /b 1
)
echo Image: %IMG%
echo Output: %OUTDIR%
cargo run --release --bin ce_extract -- "%IMG%" "%OUTDIR%" > logs\ce.log 2>&1
set "RC=%ERRORLEVEL%"
type logs\ce.log
if not "%RC%"=="0" (
  echo.
  echo It failed. The text above is also saved in logs\ce.log - send it to me.
  pause
  cd /d "%~dp0"
  exit /b 1
)
echo.
echo Done. Tell me, and I will read GAME\RAW\ce\rom-info.txt and imports.txt myself.
pause
cd /d "%~dp0"
exit /b 0
