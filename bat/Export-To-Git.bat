@echo off
rem Export-To-Git.bat - copies ONLY this project's own source into the git folder. Nothing from the game goes across.
rem It also removes two stale files from the project and checks the git folder for anything that looks like game data.
set "DEST=D:\Work\Git\NMCII"
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
if exist patch.txt (set /p PATCH=<patch.txt) else set "PATCH=unknown"
echo ==== Running patch %PATCH% ====
if not exist "%DEST%" mkdir "%DEST%"
echo [1/4] Removing two stale files from the project (runtime\patch.txt and runtime\runtime)...
if exist runtime\patch.txt del /q runtime\patch.txt
if exist runtime\runtime rmdir /s /q runtime\runtime
echo [2/4] Copying the top-level files to %DEST% ...
for %%F in (.gitignore LICENSE NOTICE.md README.md Cargo.toml Cargo.lock input.cfg) do (
  if not exist "%%F" (echo Missing %%F & goto failed)
  copy /y "%%F" "%DEST%\" >nul
)
echo [3/4] Copying the source folders (src, runtime, launcher, bat, publish)...
for %%D in (src runtime launcher bat publish) do (
  robocopy "%%D" "%DEST%\%%D" /mir /xd build /njh /njs /ndl /nfl /np >nul
  if errorlevel 8 (echo robocopy failed for %%D & goto failed)
)
echo [4/4] Checking the git folder for anything that looks like game data...
dir /s /b "%DEST%" > "%TEMP%\nmcii_export_all.txt"
findstr /i /r "\.gdi$ \.bin$ \.pvr$ \.sfd$ \.lvl$ \.vmu$ \.bmp$ \.wav$ \.xm$ \\work\\ \\GAME\\ \\logs\\ \\save\\ \\screenshots\\ \\DragonSDK\\ \\InstructionManual\\ lift_[0-9]" "%TEMP%\nmcii_export_all.txt" | findstr /v /i "\\.git\\" > "%TEMP%\nmcii_export_bad.txt"
set "BAD=0"
for %%A in ("%TEMP%\nmcii_export_bad.txt") do if %%~zA gtr 0 set "BAD=1"
if "%BAD%"=="1" (
  echo.
  echo STOP: these files in %DEST% look like game data or private files. Do NOT commit them:
  type "%TEMP%\nmcii_export_bad.txt"
  goto failed
)
echo.
echo Done. %DEST% holds the source only. Next, in that folder: git add .   then   git status   (read it), then commit.
pause
cd /d "%~dp0"
exit /b 0
:failed
echo.
echo It did not finish. Send me the text above.
pause
cd /d "%~dp0"
exit /b 1
