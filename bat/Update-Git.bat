@echo off
rem Update-Git.bat - after Make-Source.bat: copies the checked source package into your git folder, ready to commit in GitHub Desktop.
rem It never copies the project folder itself (that holds the translated game code and builds); only release\NMCII-Source, which Make-Source.bat builds from a fixed list.
setlocal
set "GIT=D:\Work\Git\NMCII"
cd /d "%~dp0"
if not exist Cargo.toml cd /d "%~dp0.."
if exist patch.txt (set /p PATCH=<patch.txt) else set "PATCH=unknown"
echo ==== Running patch %PATCH% ====
if not exist "release\NMCII-Source\README.md" (echo release\NMCII-Source is not there. Run Make-Source.bat first. & goto failed)
if not exist "%GIT%\.git" (echo %GIT% is not a git folder. Check the path at the top of this file. & goto failed)
echo Copying release\NMCII-Source to %GIT% ...
robocopy "release\NMCII-Source" "%GIT%" /MIR /XD .git /XF .gitattributes /NFL /NDL /NJH /NP
if errorlevel 8 goto failed
echo.
echo Done. Open GitHub Desktop: the changed files are listed on the Changes tab.
echo Check the list has only project files, type a summary, Commit to main, then Push origin.
pause
cd /d "%~dp0"
exit /b 0
:failed
echo.
echo Update-Git failed. Nothing was changed in the git folder.
pause
cd /d "%~dp0"
exit /b 1
