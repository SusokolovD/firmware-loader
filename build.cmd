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
if exist C:\Strawberry\c\lib\libz.a set "FW_ZLIB=-DZLIB_LIBRARY=C:/Strawberry/c/lib/libz.a -DZLIB_INCLUDE_DIR=C:/Strawberry/c/include -DPNG_LIBRARY=C:/Strawberry/c/lib/libpng.a -DPNG_PNG_INCLUDE_DIR=C:/Strawberry/c/include"
cmake -S . %FW_ZLIB% -B build-msvc -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=%QT_ROOT%" || exit /b 1
cmake --build build-msvc || exit /b 1
ctest --test-dir build-msvc --output-on-failure
