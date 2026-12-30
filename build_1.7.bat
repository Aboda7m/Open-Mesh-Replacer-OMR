@echo off
rem Open Mesh Replacer: the DLL for Skyrim 1.7.99 and newer (build-1.7\build.ps1). For 1.5.97 and 1.6 use build.bat.
rem   build_1.7.bat               build, then wait for a key
rem   build_1.7.bat --no-pause    for scripts
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build-1.7\build.ps1"
set "CODE=%ERRORLEVEL%"
if not "%CODE%"=="0" echo Stopped. The lines above say why.
if /i not "%~1"=="--no-pause" pause
exit /b %CODE%
