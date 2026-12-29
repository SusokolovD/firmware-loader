@echo off
setlocal
cd /d "%~dp0" || exit /b 1
call build.cmd --installer || exit /b 1
set /p FW_VERSION=<VERSION
set "FW_SETUP=FirmwareLoader-%FW_VERSION%-Setup.exe"
if not exist out mkdir out || exit /b 1
copy /y "build-msvc\packages\%FW_SETUP%" "out\%FW_SETUP%" >nul || exit /b 1
copy /y "build-msvc\packages\%FW_SETUP%.sha256" "out\%FW_SETUP%.sha256" >nul || exit /b 1
echo Installer: "%CD%\out\%FW_SETUP%"
