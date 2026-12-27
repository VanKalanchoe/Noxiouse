@echo off
rem Runs from any folder (the paths below are relative to scripts). GitHub's builds set CI: no waiting for a key then.
cd /d "%~dp0"
echo Installing dependencies

:: Add local vcpkg folder to PATH temporarily
set "VCPKG_ROOT=%~dp0..\NoxCore\vendors\vcpkg"
set "PATH=%VCPKG_ROOT%;%PATH%"
set VCPKG_COMMIT=2f8bf7a5bad48aaef99d80b221fca712f016ab8f

:: Define vendors directory anchored to this script's directory
set "VENDORS_DIR=%~dp0..\NoxCore\vendors"

:: The engine's own vcpkg: setup_windows_build.bat takes its toolchain file from this folder, another vcpkg on the PATH does not help
if not exist "%VCPKG_ROOT%\vcpkg.exe" (
    echo vcpkg not found. Installing automatically...

    :: The commit the engine is tested with (its packages' versions come with it)
    if not exist "%VCPKG_ROOT%" (
        echo Downloading vcpkg into "%VCPKG_ROOT%"...
        git init -q "%VCPKG_ROOT%"
        git -C "%VCPKG_ROOT%" remote add origin https://github.com/microsoft/vcpkg.git
        git -C "%VCPKG_ROOT%" fetch -q --depth 1 origin %VCPKG_COMMIT%
        if errorlevel 1 (
            echo Failed to download vcpkg.
            rmdir /S /Q "%VCPKG_ROOT%"
            exit /b 1
        )
        git -C "%VCPKG_ROOT%" checkout -q FETCH_HEAD
    ) else (
        echo vcpkg folder already exists at "%VCPKG_ROOT%"
    )

    :: Bootstrap vcpkg
    echo Bootstrapping vcpkg...
    pushd "%VCPKG_ROOT%"
    call bootstrap-vcpkg.bat
    if errorlevel 1 (
        echo Failed to bootstrap vcpkg.
        popd
        exit /b 1
    )
    popd

    :: Add vcpkg to PATH for current session
    set "PATH=%VCPKG_ROOT%;%PATH%"

    echo vcpkg installed successfully!
) else (
    echo vcpkg is already installed.
)

:: Enable binary caching for vcpkg
echo Enabling binary caching for vcpkg...
if not defined NOX_VCPKG_CACHE set "NOX_VCPKG_CACHE=%TEMP%\vcpkg-cache"
:: Create cache directory if it doesn't exist
if not exist "%NOX_VCPKG_CACHE%" mkdir "%NOX_VCPKG_CACHE%"
for %%I in ("%NOX_VCPKG_CACHE%") do set "NOX_VCPKG_CACHE=%%~fI"
set "VCPKG_BINARY_SOURCES=clear;files,%NOX_VCPKG_CACHE%,readwrite"

:: Install all dependencies at once using vcpkg with parallel installation
echo Installing all dependencies...
vcpkg install sdl3[vulkan] glm entt spdlog xxhash yaml-cpp nlohmann-json box2d freetype skia stb ktx[vulkan] tinyobjloader gamenetworkingsockets openvdb thorvg ffmpeg libvorbis catch2 --triplet=x64-windows
if errorlevel 1 (
    echo Installing the vcpkg packages failed.
    exit /b 1
)

:: slang
set SLANG_VERSION=2026.22.1
set SLANG_URL=https://github.com/shader-slang/slang/releases/download/v%SLANG_VERSION%/slang-%SLANG_VERSION%-windows-x86_64.zip
set DEST_DIR=../NoxCore/vendors/slang

:: Only download and extract if DEST_DIR does NOT exist
if not exist "%DEST_DIR%" (
    echo Downloading Slang %SLANG_VERSION%...
    curl -L "%SLANG_URL%" -o slang.zip || exit /b 1

    echo Creating destination folder...
    mkdir "%DEST_DIR%"

    echo Extracting zip AS-IS into %DEST_DIR%...
    tar -xf slang.zip -C "%DEST_DIR%"

    del slang.zip
    echo Slang downloaded and extracted into "%DEST_DIR%".
) else (
    echo Slang already installed in "%DEST_DIR%", skipping download and extraction.
)
:: -------------

 :: Streamline (NVIDIA DLSS SDK)
    set STREAMLINE_VERSION=2.14.16
    set STREAMLINE_URL=https://github.com/NVIDIA-RTX/Streamline/releases/download/v%STREAMLINE_VERSION%/streamline-sdk-v%STREAMLINE_VERSION%.zip
    set "STREAMLINE_DIR=%VENDORS_DIR%\Streamline"

    if not exist "%STREAMLINE_DIR%" (
        echo Downloading NVIDIA Streamline %STREAMLINE_VERSION%...
        curl -L "%STREAMLINE_URL%" -o "%TEMP%\streamline.zip" || exit /b 1

        echo Creating Streamline destination folder...
        mkdir "%STREAMLINE_DIR%"

        echo Extracting Streamline...
        tar -xf "%TEMP%\streamline.zip" -C "%STREAMLINE_DIR%"
        del "%TEMP%\streamline.zip"

        echo Streamline installed in "%STREAMLINE_DIR%".
    ) else (
        echo Streamline already installed in "%STREAMLINE_DIR%", skipping.
    )

    :: NRD (NVIDIA Real-Time Denoisers)
    set NRD_VERSION=v4.18.0
    set "NRD_DIR=%VENDORS_DIR%\NRD"
    set "NRD_BUILD_DIR=%TEMP%\NRD_build"

    if not exist "%NRD_DIR%" (
        echo Setting up NVIDIA Real-Time Denoisers %NRD_VERSION%...
        if exist "%NRD_BUILD_DIR%" rmdir /S /Q "%NRD_BUILD_DIR%"

        git clone --depth 1 --branch %NRD_VERSION% --recursive https://github.com/NVIDIA-RTX/NRD.git "%NRD_BUILD_DIR%" || exit /b 1
        pushd "%NRD_BUILD_DIR%"

        rem NRD v4.18.0+ moved helper scripts into Scripts\Windows\; fall back to root if older.
        if exist "Scripts\Windows\1-Deploy.bat" (
            call Scripts\Windows\1-Deploy.bat
        ) else (
            call 1-Deploy.bat
        )
        if errorlevel 1 (
            echo Failed to deploy NRD.
            popd
            exit /b 1
        )

        if exist "Scripts\Windows\2-Build.bat" (
            call Scripts\Windows\2-Build.bat
        ) else (
            call 2-Build.bat
        )
        if errorlevel 1 (
            echo Failed to build NRD.
            popd
            exit /b 1
        )

        if exist "Scripts\Windows\3-PrepareSDK.bat" (
            call Scripts\Windows\3-PrepareSDK.bat
        ) else (
            call 3-PrepareSDK.bat
        )
        if errorlevel 1 (
            echo Failed to prepare NRD SDK.
            popd
            exit /b 1
        )
        popd

        echo Copying NRD SDK into "%NRD_DIR%"...
        mkdir "%NRD_DIR%"
        xcopy /E /I /Y "%NRD_BUILD_DIR%\_NRD_SDK\*" "%NRD_DIR%"

        rem Also copy NRI SDK needed by NRDIntegration
        if exist "%NRD_BUILD_DIR%\_NRI_SDK" (
            echo Copying NRI SDK into "%NRD_DIR%"...
            xcopy /E /I /Y "%NRD_BUILD_DIR%\_NRI_SDK\*" "%NRD_DIR%"
        )
        if exist "%NRD_BUILD_DIR%\_Build\_deps\nri-src\_NRI_SDK" (
            echo Copying NRI SDK from _deps into "%NRD_DIR%"...
            xcopy /E /I /Y "%NRD_BUILD_DIR%\_Build\_deps\nri-src\_NRI_SDK\*" "%NRD_DIR%"
        )

        rmdir /S /Q "%NRD_BUILD_DIR%"
        echo NRD %NRD_VERSION% installed successfully in "%NRD_DIR%".
    ) else (
        echo NRD already installed in "%NRD_DIR%", skipping.
    )

    rem DirectX 12 Agility SDK (standalone from NRD so NRD updates never wipe it)
    set AGILITYSDK_VERSION=1.620.2
    set AGILITYSDK_URL=https://www.nuget.org/api/v2/package/Microsoft.Direct3D.D3D12/%AGILITYSDK_VERSION%
    set "AGILITYSDK_DIR=%VENDORS_DIR%\AgilitySDK"

    if not exist "%AGILITYSDK_DIR%\D3D12Core.dll" (
        echo Downloading DirectX 12 Agility SDK %AGILITYSDK_VERSION%...
        if not exist "%AGILITYSDK_DIR%" mkdir "%AGILITYSDK_DIR%"
        curl -L "%AGILITYSDK_URL%" -o "%TEMP%\agilitysdk.zip" || exit /b 1
        echo Extracting Agility SDK...
        tar -xf "%TEMP%\agilitysdk.zip" -C "%AGILITYSDK_DIR%" --strip-components=4 "build/native/bin/x64/D3D12Core.dll" "build/native/bin/x64/d3d12SDKLayers.dll"
        del "%TEMP%\agilitysdk.zip"
        echo DirectX 12 Agility SDK %AGILITYSDK_VERSION% installed in "%AGILITYSDK_DIR%".
    ) else (
        echo DirectX 12 Agility SDK already installed in "%AGILITYSDK_DIR%", skipping.
    )

    rem Steam Audio (Valve, Apache 2.0): HRTF, occlusion / transmission, reflections (docs/plans/Audio_Architecture_Plan_2026.md, A4)
    set STEAMAUDIO_VERSION=4.8.1
    set STEAMAUDIO_URL=https://github.com/ValveSoftware/steam-audio/releases/download/v%STEAMAUDIO_VERSION%/steamaudio_%STEAMAUDIO_VERSION%.zip
    set "STEAMAUDIO_DIR=%VENDORS_DIR%\steamaudio"

    if not exist "%STEAMAUDIO_DIR%\include\phonon.h" (
        echo Downloading Steam Audio %STEAMAUDIO_VERSION%...
        curl -L "%STEAMAUDIO_URL%" -o "%TEMP%\steamaudio.zip" || exit /b 1
        echo Extracting Steam Audio...
        rem The archive holds a "steamaudio" folder (include, lib per platform, doc).
        tar -xf "%TEMP%\steamaudio.zip" -C "%VENDORS_DIR%"
        del "%TEMP%\steamaudio.zip"
        echo Steam Audio installed in "%STEAMAUDIO_DIR%".
    ) else (
        echo Steam Audio already installed in "%STEAMAUDIO_DIR%", skipping.
    )

    rem RTXDI (NVIDIA RTX Direct Illumination SDK - Library Only)
    rem Note: RTXDI-Library repository does not have git tags/releases; main branch HEAD is the official v3.1.0 library SDK.
    set "RTXDI_DIR=%VENDORS_DIR%\RTXDI"

    if not exist "%RTXDI_DIR%" (
        echo Setting up NVIDIA RTXDI Library [v3.1.0 SDK]...
        git clone --depth 1 https://github.com/NVIDIA-RTX/RTXDI-Library.git "%RTXDI_DIR%"
        if errorlevel 1 (
            echo Failed to clone RTXDI Library.
            if not defined CI pause
            exit /b 1
        )
        echo RTXDI Library installed successfully in "%RTXDI_DIR%".
    ) else (
        echo RTXDI already installed in "%RTXDI_DIR%", skipping.
    )

:: FileWatch
set FILEWATCH_DIR=../NoxCore/vendors/filewatch

if not exist "%FILEWATCH_DIR%" (
    echo Downloading FileWatch...

    git clone https://github.com/ThomasMonkman/filewatch.git "%FILEWATCH_DIR%"

    if errorlevel 1 (
        echo Failed to clone FileWatch.
        if not defined CI pause
        exit /b 1
    )

    echo FileWatch installed.
) else (
    echo FileWatch already installed, skipping.
)

:: Remind about Vulkan SDK
echo.
echo Don't forget to install the Vulkan SDK from https://vulkan.lunarg.com/
echo.

echo All dependencies are installed. Next: scripts\setup_windows_build.bat
if not defined CI pause
exit /b 0
