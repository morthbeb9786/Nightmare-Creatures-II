@echo off
rem Make-Source.bat - makes release\NMCII-Source.zip: this project's own source code, ready for GitHub (next to NMCII-Setup.zip from Make-Release.bat).
rem It copies only a fixed list of folders and files, so game files, translated code (work), builds, saves and logs can never end up in it.
rem Run it from any prompt (a normal cmd window is enough).
setlocal
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
if exist patch.txt (set /p PATCH=<patch.txt) else set "PATCH=unknown"
echo ==== Running patch %PATCH% ====
if not exist release mkdir release
set "S=release\NMCII-Source"
set "RO=/E /NFL /NDL /NJH /NJS /NP /NC /NS"
echo [1/5] Removing stale files from the project...
if exist runtime\patch.txt del /q runtime\patch.txt
if exist runtime\runtime rmdir /s /q runtime\runtime
if exist bat\Export-To-Git.bat del /q bat\Export-To-Git.bat
echo [2/5] Copying the source folders...
if exist "%S%" rmdir /s /q "%S%"
mkdir "%S%"
robocopy src "%S%\src" %RO% >nul
if errorlevel 8 goto failed
robocopy runtime "%S%\runtime" %RO% /XD build >nul
if errorlevel 8 goto failed
robocopy launcher "%S%\launcher" %RO% >nul
if errorlevel 8 goto failed
robocopy publish "%S%\publish" %RO% >nul
if errorlevel 8 goto failed
robocopy bat "%S%\bat" *.bat %RO% >nul
if errorlevel 8 goto failed
echo [3/5] Copying the top-level files...
for %%f in (.gitignore LICENSE NOTICE.md README.md Cargo.toml Cargo.lock input.cfg) do (
  if not exist "%%f" (echo %%f is missing. & goto failed)
  copy /y "%%f" "%S%\" >nul
)
echo [4/5] Safety check: nothing that must never be published may be in the copy...
set "BAD="
for %%e in (gdi bin pvr sfd lvl vmu bmp wav exe zip pdb obj res) do dir /s /b "%S%\*.%%e" 2>nul | findstr /r "." >nul && set "BAD=a .%%e file"
for /r "%S%" %%f in (*.dll) do if /i not "%%~nxf"=="SDL2.dll" set "BAD=a dll that is not SDL2.dll"
dir /s /b "%S%\lift_*" 2>nul | findstr /r "." >nul && set "BAD=translated code (lift_)"
for %%d in (work logs save screenshots snapshots target release GAME DragonSDK InstructionManual) do if exist "%S%\%%d" set "BAD=folder %%d"
if defined BAD (echo STOP: the copy contains something that must not be published: %BAD% & goto failed)
echo [5/5] Making the zip...
if exist release\NMCII-Source.zip del /q release\NMCII-Source.zip
tar -a -c -f release\NMCII-Source.zip -C release NMCII-Source
if errorlevel 1 goto failed
echo.
echo Done: %CD%\release\NMCII-Source.zip
dir release\NMCII-Source.zip | find "NMCII-Source.zip"
echo The unzipped copy is in release\NMCII-Source: that folder is what goes into the git folder (run Update-Git.bat next).
pause
cd /d "%~dp0"
exit /b 0
:failed
echo.
echo Make-Source failed. Nothing was published.
pause
cd /d "%~dp0"
exit /b 1
