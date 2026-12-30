@echo off
rem Builds OMR-Menu-SMF.dll (MSVC, x64, release) and its zip: ..\dist\release\OMR-Menu-SMF-<version>.zip
rem "-P ." is required: without it xmake walks up to the main project's xmake.lua and configures and builds THAT.
setlocal
cd /d "%~dp0"
xmake f -P . -m release -a x64 -y || goto :failed
xmake build -P . || goto :failed
echo.
echo Done. The zip is in ..\dist\release
if /i not "%~1"=="--no-pause" pause
exit /b 0
:failed
echo.
echo The build failed. The lines above say where.
if /i not "%~1"=="--no-pause" pause
exit /b 1
