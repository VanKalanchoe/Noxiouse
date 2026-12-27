#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VENDORS_DIR="${ROOT_DIR}/NoxCore/vendors"

if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "WARNING: This script is tailored for macOS (detected $(uname -s)). Continuing anyway..."
fi

# Options:
#   --minimal     Install core vcpkg packages only (skip optional OpenVDB, ThorVG, and FFmpeg
#                 for a much faster first setup).
#   --no-openvdb  Skip optional OpenVDB (.vdb -> .nvdb volume cooker; avoids building Boost/TBB).
MINIMAL=0
SKIP_OPENVDB=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --minimal)
            MINIMAL=1
            SKIP_OPENVDB=1
            shift
            ;;
        --no-openvdb)
            SKIP_OPENVDB=1
            shift
            ;;
        *)
            echo "Unknown option: $1"
            exit 1
            ;;
    esac
done

ARCH="$(uname -m)"
if [[ "${ARCH}" == "arm64" ]]; then
    SLANG_ARCH="aarch64"
    VCPKG_TRIPLET="${VCPKG_TRIPLET:-arm64-osx}"
else
    SLANG_ARCH="x86_64"
    VCPKG_TRIPLET="${VCPKG_TRIPLET:-x64-osx}"
fi

mkdir -p "${VENDORS_DIR}"

echo "============================================================================"
echo "Installing Noxiouse dependencies (macOS ${SLANG_ARCH} / ${VCPKG_TRIPLET}) into:"
echo "  ${VENDORS_DIR}"
echo "Skipped on macOS (Windows/NVIDIA-only):"
echo "  - NVIDIA Streamline SDK (DLSS)"
echo "  - NVIDIA NRD / NRI SDK"
echo "  - DirectX 12 Agility SDK & D3D12MemoryAllocator"
echo "  - Vulkan SDK"
echo "============================================================================"

# ----------------------------------------------------------------------------
# 1. vcpkg + C++ packages
# ----------------------------------------------------------------------------
VCPKG_ROOT="${VENDORS_DIR}/vcpkg"
if [[ ! -x "${VCPKG_ROOT}/vcpkg" ]]; then
    if [[ ! -d "${VCPKG_ROOT}/.git" ]]; then
        echo "[1/6] Cloning vcpkg into \"${VCPKG_ROOT}\"..."
        rm -rf "${VCPKG_ROOT}"
        git clone https://github.com/Microsoft/vcpkg.git "${VCPKG_ROOT}"
    else
        echo "[1/6] vcpkg repository already cloned, bootstrapping..."
    fi
    (cd "${VCPKG_ROOT}" && ./bootstrap-vcpkg.sh -disableMetrics)
else
    echo "[1/6] vcpkg executable already present."
fi

VCPKG_CACHE_DIR="${TMPDIR:-/tmp}/vcpkg-cache"
mkdir -p "${VCPKG_CACHE_DIR}"
export VCPKG_BINARY_SOURCES="clear;files,${VCPKG_CACHE_DIR},readwrite"

VCPKG_PKGS=(
    sdl3
    glm
    entt
    spdlog
    xxhash
    yaml-cpp
    box2d
    freetype
    skia
    stb
    ktx
    tinyobjloader
    gamenetworkingsockets
    nlohmann-json
    libvorbis
    catch2
)
if [[ "${MINIMAL}" -eq 0 ]]; then
    VCPKG_PKGS+=(thorvg "ffmpeg[core,avcodec,avformat,swscale,dav1d]")
fi
if [[ "${SKIP_OPENVDB}" -eq 0 ]]; then
    VCPKG_PKGS+=(openvdb)
fi

echo "      Installing vcpkg packages (${VCPKG_PKGS[*]}) for ${VCPKG_TRIPLET}..."
"${VCPKG_ROOT}/vcpkg" install "${VCPKG_PKGS[@]}" --triplet="${VCPKG_TRIPLET}"

# ----------------------------------------------------------------------------
# 2. Slang (v2026.22.1 macOS prebuilt binaries + headers — targets MSL)
# ----------------------------------------------------------------------------
SLANG_VERSION="2026.22.1"
SLANG_URL="https://github.com/shader-slang/slang/releases/download/v${SLANG_VERSION}/slang-${SLANG_VERSION}-macos-${SLANG_ARCH}.zip"
SLANG_DIR="${VENDORS_DIR}/slang"
SLANG_ZIP="${TMPDIR:-/tmp}/noxiouse-slang-${SLANG_VERSION}-macos-${SLANG_ARCH}.zip"

SLANG_INSTALLED=""
if [[ -f "${SLANG_DIR}/NOXRHI_SLANG_VERSION" ]]; then
    SLANG_INSTALLED="$(tr -d '\r\n' < "${SLANG_DIR}/NOXRHI_SLANG_VERSION")"
fi
if [[ "${SLANG_INSTALLED}" != "${SLANG_VERSION}-macos-${SLANG_ARCH}" && -d "${SLANG_DIR}" ]]; then
    echo "[2/6] Slang \"${SLANG_INSTALLED}\" installed, ${SLANG_VERSION}-macos-${SLANG_ARCH} pinned: replacing it."
    rm -rf "${SLANG_DIR}"
fi

if [[ ! -f "${SLANG_DIR}/lib/libslang-compiler.dylib" && ! -f "${SLANG_DIR}/lib/libslang.dylib" ]]; then
    echo "[2/6] Downloading Slang ${SLANG_VERSION} (macos-${SLANG_ARCH})..."
    curl -fSL "${SLANG_URL}" -o "${SLANG_ZIP}"
    rm -rf "${SLANG_DIR}"
    mkdir -p "${SLANG_DIR}"
    echo "      Extracting Slang to \"${SLANG_DIR}\"..."
    if command -v unzip >/dev/null 2>&1; then
        unzip -q -o "${SLANG_ZIP}" -d "${SLANG_DIR}"
    else
        tar -xf "${SLANG_ZIP}" -C "${SLANG_DIR}"
    fi
    rm -f "${SLANG_ZIP}"
    echo "${SLANG_VERSION}-macos-${SLANG_ARCH}" > "${SLANG_DIR}/NOXRHI_SLANG_VERSION"
else
    echo "[2/6] Slang ${SLANG_VERSION} (macos-${SLANG_ARCH}) already present, skipping."
fi

# ----------------------------------------------------------------------------
# 3. Apple metal-cpp (Metal 4 C++ headers: Foundation, Metal, QuartzCore, MetalFX)
# ----------------------------------------------------------------------------
METAL_CPP_TAG="release/metal-cpp_macOS27.0.1_iOS27.0.1"
METAL_CPP_DIR="${VENDORS_DIR}/metal-cpp"
if [[ ! -f "${METAL_CPP_DIR}/Metal/Metal.hpp" ]]; then
    echo "[3/6] Cloning Apple metal-cpp (${METAL_CPP_TAG})..."
    rm -rf "${METAL_CPP_DIR}"
    git clone --depth 1 --branch "${METAL_CPP_TAG}" https://github.com/apple/metal-cpp "${METAL_CPP_DIR}"
else
    echo "[3/6] Apple metal-cpp already present, skipping."
fi

# ----------------------------------------------------------------------------
# 4. Steam Audio SDK (v4.8.1 — HRTF, occlusion/transmission, reflections)
# ----------------------------------------------------------------------------
STEAMAUDIO_VERSION="4.8.1"
STEAMAUDIO_URL="https://github.com/ValveSoftware/steam-audio/releases/download/v${STEAMAUDIO_VERSION}/steamaudio_${STEAMAUDIO_VERSION}.zip"
STEAMAUDIO_DIR="${VENDORS_DIR}/steamaudio"
STEAMAUDIO_ZIP="${TMPDIR:-/tmp}/noxiouse-steamaudio-${STEAMAUDIO_VERSION}.zip"

if [[ ! -f "${STEAMAUDIO_DIR}/include/phonon.h" || ! -f "${STEAMAUDIO_DIR}/lib/osx/libphonon.dylib" ]]; then
    echo "[4/6] Downloading Steam Audio ${STEAMAUDIO_VERSION}..."
    curl -fSL "${STEAMAUDIO_URL}" -o "${STEAMAUDIO_ZIP}"
    rm -rf "${STEAMAUDIO_DIR}"
    echo "      Extracting Steam Audio into \"${VENDORS_DIR}\"..."
    if command -v unzip >/dev/null 2>&1; then
        unzip -q -o "${STEAMAUDIO_ZIP}" -d "${VENDORS_DIR}"
    else
        tar -xf "${STEAMAUDIO_ZIP}" -C "${VENDORS_DIR}"
    fi
    rm -f "${STEAMAUDIO_ZIP}"
else
    echo "[4/6] Steam Audio ${STEAMAUDIO_VERSION} already present, skipping."
fi

# ----------------------------------------------------------------------------
# 5. RTXDI Library (NVIDIA RTX Direct Illumination SDK — Library Only)
# ----------------------------------------------------------------------------
RTXDI_DIR="${VENDORS_DIR}/RTXDI"
if [[ ! -d "${RTXDI_DIR}/Include" && ! -d "${RTXDI_DIR}/include" ]]; then
    echo "[5/6] Cloning RTXDI Library..."
    rm -rf "${RTXDI_DIR}"
    git clone --depth 1 https://github.com/NVIDIA-RTX/RTXDI-Library.git "${RTXDI_DIR}"
else
    echo "[5/6] RTXDI Library already present, skipping."
fi

# ----------------------------------------------------------------------------
# 6. FileWatch (header-only filesystem watcher)
# ----------------------------------------------------------------------------
FILEWATCH_DIR="${VENDORS_DIR}/filewatch"
if [[ ! -f "${FILEWATCH_DIR}/FileWatch.hpp" ]]; then
    echo "[6/6] Cloning FileWatch..."
    rm -rf "${FILEWATCH_DIR}"
    git clone --depth 1 https://github.com/ThomasMonkman/filewatch.git "${FILEWATCH_DIR}"
else
    echo "[6/6] FileWatch already present, skipping."
fi

echo
if ! command -v dotnet >/dev/null 2>&1 && [[ ! -x "/usr/local/share/dotnet/dotnet" ]]; then
    echo "NOTE: .NET 10 SDK ('dotnet') was not found in PATH."
    echo "      Coral / Nox.ScriptCore / Facerun C# scripting requires .NET 10 SDK:"
    echo "        https://dotnet.microsoft.com/download/dotnet/10.0"
    echo "      (or: brew install --cask dotnet-sdk)"
    echo
fi

echo "All macOS Noxiouse dependencies are ready in \"${VENDORS_DIR}\"."
echo "Next step: ./scripts/setup_macos_build.sh"
