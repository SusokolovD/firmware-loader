@echo off
setlocal
cd /d "%~dp0"
if not defined QT_ROOT set "QT_ROOT=C:\qt6_11_static_x64"
if not defined VSINSTALLDIR (
    for /f "tokens=*" %%i in ('"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath') do set "VSINSTALLDIR=%%i\"
)
if not defined VSINSTALLDIR exit /b 1
call "%VSINSTALLDIR%VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
set "PATH=%VSINSTALLDIR%Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSINSTALLDIR%Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
set "FW_STATIC_LIBS=OFF"
if /i "%~1"=="--standalone" set "FW_STATIC_LIBS=ON"
if /i "%~1"=="--installer" set "FW_STATIC_LIBS=ON"
if "%FW_STATIC_LIBS%"=="ON" (
    cmake -P installer\StaticDeps.cmake || exit /b 1
)
cmake -S . -B build-msvc -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DFW_STATIC_LIBS=%FW_STATIC_LIBS% "-DCMAKE_PREFIX_PATH=%QT_ROOT%" || exit /b 1
cmake --build build-msvc || exit /b 1
ctest --test-dir build-msvc --output-on-failure || exit /b 1
if /i "%~1"=="--installer" (
    cpack --config build-msvc\CPackConfig.cmake -C Release || exit /b 1
)
exit /b 0
