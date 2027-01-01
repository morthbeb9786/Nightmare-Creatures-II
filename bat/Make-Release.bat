@echo off
rem Make-Release.bat - puts the download together: release\NMCII-Setup\ and release\NMCII-Setup.zip.
rem Run it in the x64 Native Tools Command Prompt for VS (it builds the Rust tools with cargo).
rem The setup folder holds the launcher, the translator tools, the runtime SOURCE and a compiler. It holds nothing from the game.
rem TOOLCHAIN and NINJA point at the compiler and ninja.exe you already use for the Mario project: change them if you moved them.
set "TOOLCHAIN=D:\Work\NSMBUD\recomp\nsmbud-recomp-m7\toolchain"
set "NINJA=D:\Work\NSMBUD\recomp\nsmbud-recomp-m7\tools\ninja.exe"
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
if exist patch.txt (set /p PATCH=<patch.txt) else set "PATCH=unknown"
echo ==== Running patch %PATCH% ====
set "TOP=%CD%"
set "OUT=%CD%\release\NMCII-Setup"
if not exist "%TOOLCHAIN%\bin\clang++.exe" (echo Not found: %TOOLCHAIN%\bin\clang++.exe & goto failed)
if not exist "%NINJA%" (echo Not found: %NINJA% & goto failed)
if not exist logs mkdir logs
echo [1/6] Building the Rust tools (cargo)...
cargo build --release > logs\release.log 2>&1
if errorlevel 1 (echo cargo failed. See logs\release.log. Open the x64 Native Tools prompt and try again. & goto failed)
for %%T in (nmcii-recomp ce_extract lift) do if not exist "target\release\%%T.exe" (echo Missing target\release\%%T.exe & goto failed)
echo [2/6] Building the launcher...
call "%~dp0Build-Launcher.bat" nopause
set "BL=%ERRORLEVEL%"
cd /d "%TOP%"
if not "%BL%"=="0" goto failed
echo [3/6] Making a clean setup folder...
if exist "%OUT%" rmdir /s /q "%OUT%"
if exist release\NMCII-Setup.zip del /q release\NMCII-Setup.zip
mkdir "%OUT%\tools\source" "%OUT%\tools\licenses" "%OUT%\tools\defaults"
copy /y "release\NMCII Launcher.exe" "%OUT%\" >nul
copy /y publish\README-Player.txt "%OUT%\README.txt" >nul
copy /y LICENSE "%OUT%\" >nul
copy /y NOTICE.md "%OUT%\" >nul
for %%T in (nmcii-recomp ce_extract lift) do copy /y "target\release\%%T.exe" "%OUT%\tools\" >nul
copy /y "%NINJA%" "%OUT%\tools\" >nul
copy /y input.cfg "%OUT%\tools\defaults\" >nul
echo [4/6] Copying the runtime source...
robocopy runtime "%OUT%\tools\source\runtime" /e /xd build /njh /njs /ndl /nfl /np >nul
if errorlevel 8 (echo robocopy failed & goto failed)
copy /y runtime\third_party\SDL2.dll "%OUT%\tools\" >nul
copy /y runtime\third_party\SDL2-LICENSE.txt "%OUT%\tools\licenses\" >nul
echo [5/6] Copying the compiler (this takes a minute or two)...
robocopy "%TOOLCHAIN%" "%OUT%\tools\toolchain" /e /njh /njs /ndl /nfl /np >nul
if errorlevel 8 (echo robocopy failed & goto failed)
echo [6/6] Making the zip...
pushd release
tar -a -cf NMCII-Setup.zip NMCII-Setup
set "RC=%ERRORLEVEL%"
popd
if not "%RC%"=="0" (echo The zip could not be made. The folder release\NMCII-Setup is complete: zip it by hand. & goto failed)
echo.
echo Done: release\NMCII-Setup.zip
echo Now making the update zip (NMCII-Update.zip) that the launcher's UPDATE button downloads...
call "%~dp0Make-Update.bat" nopause
set "MU=%ERRORLEVEL%"
cd /d "%TOP%"
if not "%MU%"=="0" (echo The setup zip is fine, but the update zip failed. See logs\update.log. & goto failed)
echo.
echo Both are in release: NMCII-Setup.zip and NMCII-Update.zip. Put both on the same GitHub release.
pause
cd /d "%~dp0"
exit /b 0
:failed
echo.
echo It failed. Send me the text above.
pause
cd /d "%~dp0"
exit /b 1
