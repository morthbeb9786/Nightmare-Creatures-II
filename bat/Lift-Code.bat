@echo off
rem Lift-Code.bat - translates the game program (NC2_WCE.exe) from SH-4 to C++ and writes it to work\gen.
rem Run it in the x64 Native Tools Command Prompt for VS. Needs GAME\RAW\ce (run Extract-CE.bat first).
rem The output is the game translated to C++, so it stays private (game-derived): it stays on this PC and is never shared or published.
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
set "ROOT=%CD%\..\.."
set "MOD=%ROOT%\GAME\RAW\ce\modules\NC2_WCE.exe"
if not exist logs mkdir logs
if not exist "%MOD%\memory.bin" (
  echo Not found: %MOD%\memory.bin
  echo Run Extract-CE.bat first.
  pause
  cd /d "%~dp0"
  exit /b 1
)
set "LIFT_HOOKS=d6a04,d663c"
echo Output: %CD%\work\gen
cargo run --release --bin lift -- "%MOD%\memory.bin" "%MOD%\functions.txt" 10000 1000 e9000 "%CD%\work\gen" "%ROOT%\GAME\RAW\ce\imports.txt" NC2_WCE.exe > logs\lift.log 2>&1
set "RC=%ERRORLEVEL%"
type logs\lift.log
if not "%RC%"=="0" (
  echo.
  echo It failed. The text above is also saved in logs\lift.log - send it to me.
  pause
  cd /d "%~dp0"
  exit /b 1
)
echo.
echo Done. Tell me, and I will read work\gen\report.txt myself.
pause
cd /d "%~dp0"
exit /b 0
