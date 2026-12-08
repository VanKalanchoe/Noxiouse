#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

echo "Enabling Tracy profiler support in the Noxiouse build..."
echo

if ! cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build" -DNOX_ENABLE_TRACY=ON; then
    echo
    echo "CMake configuration failed. Run ./scripts/setup_macos_build.sh first if the build folder does not exist yet."
    exit 1
fi

echo
echo "Tracy is ENABLED. Rebuild NoxEditor (RelWithDebInfo recommended) and connect with Tracy Profiler."
echo "To turn Tracy off again, run ./scripts/disable_tracy.sh."
