#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

echo "Disabling Tracy profiler support in the Noxiouse build..."
echo

if ! cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build" -DNOX_ENABLE_TRACY=OFF; then
    echo
    echo "CMake configuration failed."
    exit 1
fi

echo
echo "Tracy is DISABLED. Rebuild the project for the change to take effect."
