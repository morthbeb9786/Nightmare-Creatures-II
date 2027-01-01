@echo off
rem Make-Update.bat - builds release\NMCII-Update.zip: the small download behind the launcher's UPDATE button.
rem The zip holds NMCII-Update\NMCII\ = a mirror of the player's game folder (NMCII Launcher.exe, README.txt, update.txt, tools\...), so it can also be dragged over their NMCII folder,
rem plus HOW TO UPDATE.txt. It never holds the translated game, game files or the compiler: those stay in the player's own install (the compiler was kept by the 0.7.2 install).
rem Make-Release.bat runs this at its end. It can also be run alone in the x64 Native Tools Command Prompt for VS (it builds the Rust tools and the launcher first).
rem Put NMCII-Update.zip on the same GitHub release as NMCII-Setup.zip. Name it exactly NMCII-Update.zip: the launcher looks for that name.
setlocal
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
if not exist logs mkdir logs
if not exist release mkdir release
if exist patch.txt (set /p PATCH=<patch.txt) else set "PATCH=unknown"
echo ==== Running patch %PATCH% ====
echo === UPDATE BUILD STARTED %date% %time% === > logs\update.log
set "TOP=%CD%"
set "BV=unknown"
for /f "usebackq delims=" %%V in (`powershell -NoProfile -Command "$m = Select-String -Path launcher\launcher.cpp -Pattern 'GAME_VERSION = L.(\d+\.\d+\.\d+)'; if ($m) { $m.Matches[0].Groups[1].Value }"`) do set "BV=%%V"
if "%BV%"=="unknown" (echo Could not read GAME_VERSION from launcher\launcher.cpp. & goto failed)
echo [1/5] Building the Rust tools (cargo)...
cargo build --release >> logs\update.log 2>&1
if errorlevel 1 (echo cargo failed. See logs\update.log. Open the x64 Native Tools prompt and try again. & goto failed)
for %%T in (nmcii-recomp ce_extract lift) do if not exist "target\release\%%T.exe" (echo Missing target\release\%%T.exe & goto failed)
echo [2/5] Building the launcher...
call "%~dp0Build-Launcher.bat" nopause
set "BL=%ERRORLEVEL%"
cd /d "%TOP%"
if not "%BL%"=="0" goto failed
echo [3/5] Making the update folder...
set "UPD=release\NMCII-Update"
if exist "%UPD%" rmdir /s /q "%UPD%"
if exist release\NMCII-Update.zip del /q release\NMCII-Update.zip
set "MIR=%UPD%\NMCII"
mkdir "%MIR%\tools\source\runtime"
if errorlevel 1 goto failed
robocopy runtime "%MIR%\tools\source\runtime" /e /xd build /njh /njs /ndl /nfl /np >nul
if errorlevel 8 (echo robocopy failed & goto failed)
for %%T in (nmcii-recomp ce_extract lift) do copy /y "target\release\%%T.exe" "%MIR%\tools\" >nul
copy /y runtime\third_party\SDL2.dll "%MIR%\tools\" >nul
copy /y "release\NMCII Launcher.exe" "%MIR%\" >nul
if errorlevel 1 goto failed
rem the list of source files: the launcher removes any older source file that is not in it
dir /b /a-d "%MIR%\tools\source\runtime" > "%MIR%\update-files.txt"
> "%MIR%\update.txt" echo product=NMCII-Update
>> "%MIR%\update.txt" echo version=%BV%
>> "%MIR%\update.txt" echo patch=%PATCH%
>> "%MIR%\update.txt" echo made=%date% %time%
if exist publish\README-Player.txt copy /y publish\README-Player.txt "%MIR%\README.txt" >nul
echo [4/5] Writing HOW TO UPDATE.txt...
set "HT=%UPD%\HOW TO UPDATE.txt"
> "%HT%" echo HOW TO UPDATE NMCII to version %BV% (%PATCH%)
>> "%HT%" echo Your saved games and settings are kept. Your game disc is not needed again.
>> "%HT%" echo.
>> "%HT%" echo The easy way: open your NMCII launcher. When a newer version is on GitHub the big button says UPDATE: press it and keep the window open until it says Updated.
>> "%HT%" echo.
>> "%HT%" echo By hand (if you have this zip already):
>> "%HT%" echo 1. Close the game and the NMCII launcher.
>> "%HT%" echo 2. Open the launcher, press "Update file..." and choose NMCII-Update.zip (leave it zipped). It does the rest.
>> "%HT%" echo    Or: find YOUR "NMCII" folder (the one with "NMCII Launcher.exe" inside it), open the "NMCII" folder next to this text file, select everything inside it
>> "%HT%" echo    and drag it into YOUR NMCII folder, answer "Replace the files in the destination", then open "NMCII Launcher.exe" and press UPDATE.
>> "%HT%" echo 3. Updating takes about ten minutes to half an hour (the game is rebuilt on your PC). When it says Updated, press PLAY.
>> "%HT%" echo.
>> "%HT%" echo This update works on a game that was installed with version 0.7.2 or later. On an older install (0.7.0 or 0.7.1) run the full NMCII-Setup.zip once instead: your saves stay.
echo [5/5] Making the zip...
tar -a -c -f release\NMCII-Update.zip -C release NMCII-Update
if errorlevel 1 goto failed
rmdir /s /q "%UPD%"
echo === UPDATE BUILD OK %date% %time% === >> logs\update.log
echo.
echo Done: %CD%\release\NMCII-Update.zip   (version %BV%, %PATCH%)
dir release\NMCII-Update.zip | find "NMCII-Update.zip"
echo Put NMCII-Update.zip and NMCII-Setup.zip on the same GitHub release, and make that release the latest one.
if /i not "%1"=="nopause" pause
cd /d "%~dp0"
exit /b 0
:failed
echo === UPDATE BUILD FAILED %date% %time% === >> logs\update.log
echo.
echo The update build failed. Send me logs\update.log and the messages above.
if /i not "%1"=="nopause" pause
cd /d "%~dp0"
exit /b 1
