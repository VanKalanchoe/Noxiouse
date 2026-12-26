@echo off
rem Runs from any folder. Options are passed on to CMake, e.g. setup_windows_build.bat -DNOX_BUILD_TESTS=ON
cd /d "%~dp0"
echo Configuring Noxiouse with Visual Studio 2026 + ClangCL...

cmake -S .. -B ../build -G "Visual Studio 18 2026" -T ClangCL -A x64 -DCMAKE_TOOLCHAIN_FILE=..\NoxCore\vendors\vcpkg\scripts\buildsystems\vcpkg.cmake %*
if errorlevel 1 (
    echo.
    echo CMake configuration failed.
    if not defined CI pause
    exit /b 1
)

echo.
echo CMake configuration successful.
if not defined CI pause
exit /b 0
