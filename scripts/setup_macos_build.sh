#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build"
VCPKG_TOOLCHAIN="${ROOT_DIR}/NoxCore/vendors/vcpkg/scripts/buildsystems/vcpkg.cmake"

ARCH="$(uname -m)"
if [[ "${ARCH}" == "arm64" ]]; then
    VCPKG_TRIPLET="${VCPKG_TRIPLET:-arm64-osx}"
else
    VCPKG_TRIPLET="${VCPKG_TRIPLET:-x64-osx}"
fi

# Options:
#   --xcode    Generate an Xcode project (default on macOS)
#   --ninja    Generate Ninja build files instead of Xcode
#   --make     Generate Unix Makefiles instead of Xcode
#   --tests    Enable command-line engine tests (-DNOX_BUILD_TESTS=ON)
#   --release  Configure Release build type (for single-config generators)
#   --debug    Configure Debug build type (default for single-config generators)
# Any other arguments are forwarded directly to CMake (e.g. -DNOX_WITH_MCP=OFF).
GENERATOR="Xcode"
BUILD_TESTS=0
BUILD_TYPE="Debug"
EXTRA_ARGS=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        --xcode)
            GENERATOR="Xcode"
            shift
            ;;
        --ninja)
            GENERATOR="Ninja"
            shift
            ;;
        --make)
            GENERATOR="Unix Makefiles"
            shift
            ;;
        --tests)
            BUILD_TESTS=1
            shift
            ;;
        --release)
            BUILD_TYPE="Release"
            shift
            ;;
        --debug)
            BUILD_TYPE="Debug"
            shift
            ;;
        *)
            EXTRA_ARGS+=("$1")
            shift
            ;;
    esac
done

CMAKE_ARGS=(
    -S "${ROOT_DIR}"
    -B "${BUILD_DIR}"
)

if [[ -f "${VCPKG_TOOLCHAIN}" ]]; then
    CMAKE_ARGS+=("-DCMAKE_TOOLCHAIN_FILE=${VCPKG_TOOLCHAIN}" "-DVCPKG_TARGET_TRIPLET=${VCPKG_TRIPLET}")
else
    echo "WARNING: vcpkg toolchain not found at \"${VCPKG_TOOLCHAIN}\"."
    echo "         Run ./scripts/install_macos_dependencies.sh first."
fi

if [[ "${BUILD_TESTS}" -eq 1 ]]; then
    CMAKE_ARGS+=(-DNOX_BUILD_TESTS=ON)
fi

if [[ "${GENERATOR}" == "Xcode" ]]; then
    echo "Configuring Noxiouse for macOS (${VCPKG_TRIPLET}) with Xcode (Metal 4 backend)..."
    CMAKE_ARGS+=(-G "Xcode")
elif [[ "${GENERATOR}" == "Ninja" ]]; then
    echo "Configuring Noxiouse for macOS (${VCPKG_TRIPLET}) with Ninja (${BUILD_TYPE}, Metal 4 backend)..."
    CMAKE_ARGS+=(-G "Ninja" "-DCMAKE_BUILD_TYPE=${BUILD_TYPE}")
else
    echo "Configuring Noxiouse for macOS (${VCPKG_TRIPLET}) with Unix Makefiles (${BUILD_TYPE}, Metal 4 backend)..."
    CMAKE_ARGS+=(-G "Unix Makefiles" "-DCMAKE_BUILD_TYPE=${BUILD_TYPE}")
fi

if [[ ${#EXTRA_ARGS[@]} -gt 0 ]]; then
    CMAKE_ARGS+=("${EXTRA_ARGS[@]}")
fi

if ! cmake "${CMAKE_ARGS[@]}"; then
    echo
    echo "CMake configuration failed. Make sure you ran ./scripts/install_macos_dependencies.sh first."
    exit 1
fi

echo
if [[ "${GENERATOR}" == "Xcode" ]]; then
    echo "Xcode project generated: \"${BUILD_DIR}/Noxiouse.xcodeproj\""
    echo "Open it in Xcode or build with: cmake --build \"${BUILD_DIR}\" --config ${BUILD_TYPE} --parallel"
else
    echo "Build configured in: \"${BUILD_DIR}\""
    echo "Build with: cmake --build \"${BUILD_DIR}\" --parallel"
fi
