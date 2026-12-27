@echo off
rem Survey-Code.bat - disassembles the game program (NC2_WCE.exe) and writes a summary of its code to work\survey.
rem Run it in the x64 Native Tools Command Prompt for VS. Needs GAME\RAW\ce (run Extract-CE.bat first).
rem The output holds game-derived code: it stays on this PC and is never shared or published.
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
echo Output: %CD%\work\survey
cargo run --release --bin sh4_survey -- "%MOD%\memory.bin" "%MOD%\functions.txt" 10000 1000 e0ec0 "%CD%\work\survey" > logs\survey.log 2>&1
set "RC=%ERRORLEVEL%"
type logs\survey.log
if not "%RC%"=="0" (
  echo.
  echo It failed. The text above is also saved in logs\survey.log - send it to me.
  pause
  cd /d "%~dp0"
  exit /b 1
)
echo.
echo Done. Tell me, and I will read work\survey\survey.txt myself.
pause
cd /d "%~dp0"
exit /b 0
